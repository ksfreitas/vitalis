#pragma once
// Cold-path JSON of the Windows shell: the tray layout, the capabilities document and the typed
// validation error that vitalis-core returns through the C ABI (contracts.md, "C ABI").
//
// The parsers use Windows.Data.Json through C++/WinRT and have no UI, so the resident process,
// the settings process and tests.exe share them.
//
// Threading: callable from any thread. WinRT needs an apartment on the calling thread. The first
// call on a thread starts a multithreaded apartment with winrt::init_apartment, unless the thread
// already has one: a caller that initialized COM first (single- or multithreaded) keeps its
// apartment, and RPC_E_CHANGED_MODE from the attempt is accepted. The apartment that this module
// starts lasts until the thread exits.
//
// Errors: the functions never throw. Malformed JSON, a missing required member, a required member
// of the wrong type and a required value out of range give std::nullopt. So does an optional member
// of the wrong type or out of range, except the optional members that ParsePanelDetails reads
// leniently: those keep their default. They are the hero's unit, state and reason; busiest_slot;
// fps_reason; free_total_partial; a process's gpu_slot; the GPU texts; a disk's reason, health, health_pct_used and
// temp_text; the members of the link (a link
// that is not valid is left out); the text, code or value of a subtitle or numbers entry while one of them is valid; and the label,
// kind and sum of such an entry; and the history of a numbers entry, of a GPU field or of a disk field.
// Unknown members are
// ignored, so a newer core can add fields without breaking this shell (additive changes keep the
// contract version).

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vitalis {

// One slot of the tray layout: one notification-area icon, in display order.
struct LayoutSlot {
    uint16_t slot = 0;               // the index that VtReading.slot refers to
    std::string indicator;           // catalog id, e.g. "cpu", "gpu", "disk:0", "net.down"
    std::string label;               // tray label, e.g. "CPU", "GPU1", "SSD", "DN" or "UP" (the unit letter comes as unit_letter)
    std::string style;               // "number", "bar" or "columns"
    std::string module;              // module code, e.g. "cpu", "gpu", "net"
    std::optional<uint8_t> gpuSlot;  // 0 to 3 for a per-GPU indicator
    bool alertColor = true;          // alert_color: warning and critical color the value
    std::string diskId;              // disk_id: the volume of a disk slot; empty when absent
};

// The tray layout as vt_layout returns it. revision is "layout_revision".
struct Layout {
    uint32_t revision = 0;
    std::vector<LayoutSlot> slots;
};

// Parses {"layout_revision": n, "slots": [...]}. Required per slot: slot (0 to 65535), indicator,
// label, style and module. gpu_slot (0 to 3), disk_id (string) and alert_color (bool) are optional;
// alert_color defaults to true, and disk_id stays empty when absent.
std::optional<Layout> ParseLayout(std::string_view json);

struct ModuleAvailability {
    bool available = false;
    std::string reason;  // reason code of the contract ("no_sensor", ...); empty when available
};

struct GpuCapability {
    uint8_t slot = 0;  // 0 to 3
    std::string name;
    std::string kind;  // "integrated" or "discrete"
    std::vector<std::string> fields;
};

struct VolumeCapability {
    std::string id;     // volume GUID path, e.g. "\\\\?\\Volume{...}\\"
    std::string mount;  // e.g. "C:\\"
    std::string name;
    bool system = false;
    uint64_t totalBytes = 0;
};

// capabilities.json, also returned by vt_capabilities. Keeps the contract's schema 1 only.
struct Capabilities {
    uint32_t schema = 1;
    int64_t writtenAtMs = 0;
    std::map<std::string, ModuleAvailability> modules;  // keyed by module code
    std::vector<GpuCapability> gpus;
    std::vector<VolumeCapability> volumes;
    ModuleAvailability fps;
    // The status codes of the optional "sensors" object, keyed by source ("cpu_temperature", "board", "memory_temperature",
    // "power", "gpu_power"). Empty when the object is absent, as on macOS. The codes are text; the shell maps them.
    std::map<std::wstring, std::wstring> sensors;
};

// Parses the capabilities document. Requires schema 1, written_at_ms, modules, gpus, volumes and fps. The optional sensors
// object is read into sensors.
std::optional<Capabilities> ParseCapabilities(std::string_view json);

// The hero value of a panel: the large number at the top of the panel.
struct PanelHero {
    std::optional<double> value;  // absent (null) when the reading is unavailable
    uint8_t unit = 0;             // VtUnit
    std::string text;             // formatted, e.g. "53%"
    uint8_t state = 0;            // VtState
    uint8_t reason = 0;           // reason code of the contract when unavailable (1 to 8); 0 when none
    std::optional<double> warn;   // warning limit in the unit of value; absent without thresholds or without a value
    std::optional<double> crit;   // critical limit, same rules as warn
};

// One series of a history chart: its key, and its role when the row has series of several kinds (1 performance cores,
// 2 efficiency cores, 3 download, 4 upload; absent when none). The role is any integer: a role outside 1 to 4 is kept,
// and the shells ignore the roles they do not know.
struct RowHistorySeries {
    std::string key;
    std::optional<int> role;
};

// The history of a numbers row or of a card field: the VtUnit of its values and 1 to 4 series.
struct RowHistory {
    int unit = 0;  // VtUnit
    std::vector<RowHistorySeries> series;
};

// A key and its formatted text: subtitle and numbers of a panel, e.g. {"user", "16%"}. An entry may carry a
// code instead of text (e.g. {"mode", "boost"}); the shell maps the code to its words, so text is
// empty for such an entry. A subtitle entry may also carry a boolean flag instead, e.g. {"connected", true}.
struct PanelText {
    std::string key;
    std::string text;
    std::string code;
    std::optional<bool> flag;  // absent when the entry has no boolean value
    std::string label;         // the raw source name some entries carry (e.g. a sensor name); empty when absent or not a string
    std::string kind;          // a zone's kind: cpu, cpu_die, board, memory, acpi or other; empty when absent or not a string
    bool sum = false;          // power_total: true when the total is the sum of the measured parts; false when absent
    std::optional<RowHistory> history;  // the history of a numbers row; absent when the core sends none or it is malformed
};

// One monitored disk of the "disks" list of a disk panel. The system disk has the empty id.
struct PanelDisk {
    std::string id;
    std::string volumeId;           // series id of the volume when the core sends it (volume_id); may be empty
    std::string label;
    std::optional<double> usedPct;  // occupied percentage; absent (null) when the disk is unavailable
    uint8_t state = 0;              // VtState
    uint8_t reason = 0;             // reason code (1 to 9) when the disk is unavailable; 0 when none
    std::string freeText;           // formatted free space; empty when absent
    std::string readText;           // formatted read rate; empty when absent
    std::string writeText;          // formatted write rate; empty when absent
    int health = 0;            // health code: 1 verified, 2 failing; 0 when the disk reports none (health)
    int healthPctUsed = -1;    // endurance used, 0 to 100 percent; -1 when unknown (health_pct_used)
    std::string tempText;      // formatted temperature of this disk; empty when absent (temp_text)
    // The histories of the fields, each absent when the core sends none or it is malformed (history_<field>).
    std::optional<RowHistory> historyUsed;
    std::optional<RowHistory> historyRead;
    std::optional<RowHistory> historyWrite;
    std::optional<RowHistory> historyTemp;
};

// One row of the process list of a panel, e.g. {"Navegador", 17.7, "17,7%"}.
struct PanelProcess {
    std::string name;
    double value = 0.0;
    std::string text;
    std::optional<uint8_t> gpuSlot;  // GPU panel only: the GPU the process uses, 0 to 3
};

// The class of a logical processor: the performance cores or the efficiency cores of a hybrid processor (contracts.md,
// "cores").
enum class CoreClass : std::uint8_t { Performance, Efficiency };

// One logical processor of the CPU panel (the "cores" list): its usage in percent, 0 to 100, and its class.
struct PanelCore {
    double usage = 0.0;
    CoreClass cls = CoreClass::Performance;
};

// The mean usage of each class that has cores (the "core_groups" of the CPU panel). A class without cores has no value.
struct PanelCoreGroups {
    std::optional<double> performance;
    std::optional<double> efficiency;
};

// The installed memory of the Memory panel (the "hardware" of vt_panel_details, read from the SMBIOS table).
struct PanelMemoryHardware {
    int modules = 0;                              // the number of installed modules
    std::optional<std::uint64_t> installedBytes;  // the sum of the module sizes; absent when no module reports a size
    std::string type;                             // e.g. "DDR5"; empty when the core left it out
    std::optional<std::int64_t> speedMts;         // configured speed in mega-transfers per second; absent when unknown
};

// One process of the Network panel's list (ADR 0009): the total rate and the two directions, as the core formats them.
struct PanelNetProcess {
    std::string name;
    double valueBytesPerS = 0.0;  // download plus upload bytes per second
    std::string text;             // the total, formatted by the core
    std::string downText;         // download, formatted; empty when absent
    std::string upText;           // upload, formatted; empty when absent
};

// The link of the Network panel: the "link" object of vt_panel_details. An ethernet link has the speed text; a wifi link
// has the codes of its standard and band and the channel, each one optional.
struct PanelLink {
    std::string kind;                 // "ethernet" or "wifi"
    std::string speedText;            // ethernet: the speed, formatted by the core (e.g. "1 Gbps"); empty when absent
    std::string standard;             // wifi: the standard code ("legacy", "wifi4" to "wifi7"); empty when absent
    std::string band;                 // wifi: the band code ("2.4", "5" or "6"); empty when absent
    std::optional<unsigned> channel;  // wifi: the channel number; absent when the core left it out
};

// One GPU of the GPU panel (the "gpus" list of vt_panel_details). A text is empty when the core left the field
// out, because the driver does not report it; the shell shows an em dash for it.
struct PanelGpu {
    uint8_t slot = 0;               // 0 to 3
    std::string name;               // device name from the driver
    std::string kind;               // "integrated" or "discrete"
    std::optional<double> usage;    // percent; absent when not reported
    std::string usageText;
    std::string vramUsedText;
    std::string vramTotalText;
    std::string temperatureText;
    std::string clockText;
    std::string powerText;
    std::string fanText;
    // The histories of the fields, each absent when the core sends none or it is malformed (history_<field>).
    std::optional<RowHistory> historyUsage;
    std::optional<RowHistory> historyVram;
    std::optional<RowHistory> historyTemperature;
    std::optional<RowHistory> historyClock;
    std::optional<RowHistory> historyPower;
    std::optional<RowHistory> historyFan;
};

// vt_panel_details: the envelope of the open panel (contracts.md, "vt_panel_details").
struct PanelData {
    std::string module;  // module code of the panel, e.g. "cpu"
    PanelHero hero;
    std::vector<PanelText> subtitle;
    std::vector<PanelText> numbers;
    std::vector<PanelProcess> processes;
    std::vector<PanelGpu> gpus;           // GPU panel only, in the core's order
    std::optional<uint8_t> busiestSlot;   // GPU panel only: the GPU with the highest usage; absent when none
    uint8_t fpsReason = 0;                // GPU panel only: reason code (1 to 8) while frame rate is on and unavailable; 0 when none
    std::vector<PanelDisk> disks;         // disk panel only: every monitored disk, in the settings' order
    std::optional<std::string> cpuModel;               // CPU panel only: the processor name, when the core sends it
    std::vector<PanelCore> cores;                      // CPU panel: one per logical processor; empty on a gap reading
    PanelCoreGroups coreGroups;                        // CPU panel: the mean usage of each class with cores
    std::optional<int> coresReason;                    // CPU panel: reason code (1 to 9) while the rings are unavailable
    std::optional<PanelMemoryHardware> memoryHardware; // Memory panel only: the installed memory; absent when unknown
    std::optional<int> hardwareReason;                 // Memory panel: reason code (1 to 9) while the hardware is unknown
    std::vector<PanelNetProcess> netProcesses;         // Network panel only: the processes that use the network
    std::optional<int> netProcessesReason;             // any panel: reason code (1 to 9) while its process list is hidden
    std::optional<std::uint64_t> freeTotalBytes;       // disk panel: free bytes of the listed disks; absent when none is known
    bool freeTotalPartial = false;                     // disk panel: a listed disk has no known free space and is left out
    std::optional<std::uint64_t> totalBytes;           // memory panel: physical total of this tick; absent while unavailable
    bool processListSent = false;                      // network panel: the "processes" key was sent, even as an empty list
    std::optional<PanelLink> link;                     // network panel only: the link; absent when the core sends none or it is not valid
};

// Parses {"module", "hero", "subtitle", "numbers", "processes", "gpus", "busiest_slot", "fps_reason"}, and the fields of
// the CPU, Memory and Network panels: "model", "cores", "core_groups", "cores_reason", "hardware", "hardware_reason" and
// "processes_reason" and "link". module and hero (with text) are required; the lists are empty when absent. An entry needs a key and
// one of text, code or a boolean value; an entry without them gives nullopt. Each disk of "disks" needs id, label and
// state (0 to 4); used_pct is optional and may be null, the texts and volume_id are optional strings, and reason (1 to 9)
// is kept only when it is in range; health (1 or 2), health_pct_used (0 to 100) and temp_text are optional the same way.
// Each GPU needs
// slot (0 to 3), name and kind; its usage is optional, and its texts are empty when absent. Each core needs usage (0 to
// 100) and class ("performance" or "efficiency"). A reason code is an integer from 1 to 9. The network list is read only
// for the module "net", from the same "processes" array as the generic list. The hero's "warn" and "crit" are optional numbers;
// the disk's "free_total_bytes" and "free_total_partial" and the memory's "total_bytes" are optional, and "processes" marks the
// network list as sent (processListSent). The link is read for the module "net" only: a link that is not an object or has no
// kind is left out, a speed_text, standard or band of another type is left empty, and a channel outside 1 to 233 is left out.
// The "history" of a numbers entry, and each "history_<field>" member of a GPU or a disk, is optional and lenient: a history
// is {"unit": integer, "series": 1 to 4 objects, each with a string key and an optional integer role}. A malformed history is
// left out; the entry, GPU or disk keeps its other fields and the list and panel still parse.
std::optional<PanelData> ParsePanelDetails(std::string_view json);

// The typed error of a rejected settings patch, e.g.
// {"field": "indicators[2].warn", "code": "out_of_range", "min": 0, "max": 100}.
struct ValidationError {
    std::string field;
    std::string code;
    std::optional<double> min;
    std::optional<double> max;
};

// Parses the error object. Requires field and code; min and max are optional numbers.
std::optional<ValidationError> ParseValidationError(std::string_view json);

// The outcome of the release check, as vt_update_evaluate returns it (contracts.md, "GitHub releases").
struct UpdateOutcome {
    std::string status;      // "update_available", "up_to_date", "not_configured", "rate_limited", "not_found" or "error"
    std::string latest;      // latest version without the v prefix; empty when absent
    std::string releaseUrl;  // release page; empty when absent
};

// Parses {"status", "latest", "release_url", "cache"}. status is required and must be a string; latest and
// release_url are optional strings; cache and any other member are ignored.
std::optional<UpdateOutcome> ParseUpdateOutcome(std::string_view json);

}  // namespace vitalis
