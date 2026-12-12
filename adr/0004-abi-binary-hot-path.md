# ADR 0004: Binary hot path and JSON cold path in the C ABI

- Status: Accepted
- Date: 2026-12-05
- Feature: [Vitalis system monitor](../specs/archived/vitalis-system-monitor/spec.md)

## Context

The core is called from C++ on Windows and from Swift on macOS. Every tick is a hot path: it runs once per update interval, at 1 s by default (Q3). A JSON snapshot on every tick, as in the telaviva-oled style, means allocation and parsing on each tick. The ABI is versioned, and any change that is not additive needs a version bump and an ADR (contracts.md).

Source: [architecture.md](../specs/archived/vitalis-system-monitor/architecture.md), Technical Decision 6; [contracts.md](../specs/archived/vitalis-system-monitor/contracts.md), C ABI.

## Decision

`include/vitalis_core.h` is hand-written, as in telaviva-oled, with `VT_CORE_ABI_VERSION 1u`.

- **Hot path (binary).** Every `vt_tick` returns a pointer to a core-owned `VtFrame`, which holds fixed-size `VtReading` structs. Each reading carries the value, state, unit, a changed flag, a bar level, the last five samples for the columns style and short formatted text. The `VtReading` struct is 64 bytes. The pointer stays valid until the next `vt_tick` or `vt_destroy`.
- **Cold path (JSON or typed binary).** Layout, settings, capabilities, panel details and history queries are called on demand. Each returns a core-owned buffer, JSON or the binary history response, which the shell frees with `vt_buffer_free`.
- All exports are `extern "C"`, wrap `catch_unwind`, check for null pointers and validate the handle. Buffers are owned by Rust. Options JSON is capped at 64 KiB and rejects unknown fields (`deny_unknown_fields`).
- The ABI is synchronous. It has no callbacks, so the callback machinery of telaviva-oled is not ported.

## Alternatives Considered

- **JSON snapshots only.** Simpler, but every tick allocates and parses, which means steady garbage on the hottest path.
- **A cbindgen-generated header.** telaviva-oled chose a hand-written header with a contract test, and Vitalis follows that choice.

## Consequences

- Reading a frame from C++ or Swift costs nothing beyond reading memory, because `VtReading` is plain data.
- The struct layout is part of the ABI. The header contract test checks sizes and offsets, including the 64-byte `VtReading`.
- A change that is not additive bumps `VT_CORE_ABI_VERSION` and needs an ADR.
- The shells must read the frame before the next call, because the pointer is valid only until then.
- The cold path keeps the flexibility and versioning of JSON where the cost does not matter.

## Amendment 2026-12-07: panel details on the tick path

`vt_panel_details` is not only a cold call. While a panel is open, the shell calls it on every core tick:

- The shell runs `RefreshPanel` after each tick (`native/windows/Vitalis/Host/App.cpp:485-486`), and that calls `CoreBridge::PanelDetails` (`native/windows/Vitalis/Host/App.cpp:751-758`, `native/windows/Vitalis/Host/CoreBridge.cpp:327-336`).
- The core builds the answer as JSON (`crates/vitalis-core/src/panel.rs:129-139`), and the shell parses it (`native/windows/Platform/CoreJson.cpp:601`).

So a JSON document is built and parsed on every tick while a panel is open. AGENTS.md says that the per-tick path passes binary data only, and this call does not. This amendment records the fact. It does not choose between a binary panel call and a change to that rule. The original text above is kept unchanged.

## Amendment 2026-12-05

- `VtReading.long_text` is 20 bytes (`char long_text[20]`, 19 characters plus NUL), not 24. The original 24 made the struct 68 bytes instead of the intended 64, because the listed fields sum to 68. The longest expected text is about 13 characters. The header checks the size at compile time.
- The `vt_history_query` layout places all series blocks first, one after another, and then one `f32 period_peak` per series after the last block. The peaks are not interleaved with the series blocks.

## Amendment (2026-12-08)

The default update interval is 3 s on macOS and 1 s on Windows. The text above says 1 s by default (Q3), which is still the Windows value only.

- **Mechanism.** The default is a compile-time choice in `crates/vitalis-core/src/settings.rs` (`DEFAULT_UPDATE_INTERVAL_S`, line 45, `cfg!(target_os = "macos")`). `Settings::default` and the load path use it when the member is absent, when `settings.json` is corrupt, and on a reset. The ABI is unchanged: the interval is a settings member read on the cold path, and no struct, header field or `VT_CORE_ABI_VERSION` changes.
- **Trade-off.** Lightness is the first criterion (AGENTS.md), and a longer interval on macOS means fewer menu bar redraws. This is a design choice taken on that criterion. The idle checks are recorded as Pass (`specs/archived/vitalis-system-monitor/validation/macos-checklist.md`, SC-001).
- **Existing files.** A `settings.json` that already holds `update_interval_s` keeps its value on macOS. Only a file without the member, or a reset, takes the new default. The range stays 1 to 10 s.

## Amendment 2026-12-09: history reply layout and flags

Feature: [popup-history-storage](../specs/archived/popup-history-storage/contracts.md), section 3, with ADR 0019 and ADR 0020. The history reply changes in step with both shells: the macOS `CoreBridge` decoder is updated in the same change. The Windows `HistoryResult` decoder is updated with the Windows shell, which is pending (deferred by the owner); until then it does not accept the new reply. The original text above and the amendment of 2026-12-05 are kept unchanged.

The `vt_history_query` reply is a binary buffer on the cold path, freed with `vt_buffer_free`. Its layout is:

```
u32 bars, u32 series, i64 start_wall_ms, u32 step_ms, u32 flags      (24 bytes)
series × bars × (f32 avg, f32 max)
series × f32 period_peak
series × f32 period_min      (present when flags & 1)
series × f32 period_avg      (present when flags & 1)
```

- `flags` replaces the reserved `u32` of the header, which was always 0 before. Bit 0 means "stats present". The core always sets it. The macOS shell rejects a reply without it, through the exact-size check; the Windows decoder does the same when the Windows shell is updated.
- `period_min` is the lowest finite source-bucket average in the window, or NaN when there is none. `period_avg` is the mean of the finite source-bucket averages in the window, or NaN when there is none. Both are computed over the source buckets of the chosen tier, not over the downsampled bars.
- Size: `24 + series × (bars × 8 + 12)` bytes.
- The blocks keep the order of the amendment of 2026-12-05. All series blocks come first, then one `period_peak` per series, then one `period_min` per series and one `period_avg` per series.
- No struct size and no field offset change. The header comment of `include/vitalis_core.h`, `api.md` and `tests/header_contract.rs` change in the same commit as the Rust code (AGENTS.md).
