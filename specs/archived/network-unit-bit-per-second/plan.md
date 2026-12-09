# Chore: Add the bit/s unit to the network indicators and make it the default for new installs

**Status:** Archived 2026-12-08. Decision record: [ADR 0015](../../../adr/0015-network-rates-in-bits.md). Implemented in commit e19b2fe; what remains Not run is listed in [Implementation status](#implementation-status-2026-12-08).

## Chore Description

The network indicators (`net.down` and `net.up`) offer a tray unit with three choices: automatic (KiB/s, MiB/s or GiB/s by the rate), KiB/s and MiB/s. This chore adds a fourth choice, **bit/s**, and makes it the unit of a new installation.

What the owner asked for (2026-12-08):

1. A bit/s unit in the network unit option, on both shells (Windows Settings and macOS Settings).
2. The unit is shown in the indicator text: the tray number carries a bit/s letter, and the long text of the reading (the tooltip text) reads in bit/s.
3. It is the default for new installations. Existing installations keep what they have: an absent `unit` still means automatic (KiB/s, MiB/s, GiB/s), so a user who never chose a unit is not changed behind their back.

### Decisions taken in this plan

- **Stored value.** `"unit": "bit"` on `net.down` and `net.up`. `auto` stays the absent member and is never written (unchanged rule). The values are now `auto`, `kib`, `mib` and `bit`.
- **New installs.** A missing `settings.json` is a first run and gets `default_settings()`. `default_indicator()` in `crates/vitalis-core/src/settings.rs` writes `unit: Some("bit")` for `net.down` and `net.up`. Files that already exist are not touched, because their `unit` member is absent (automatic) or set, and the loader keeps it. **Restore default** (one indicator or all indicators) goes back to the catalog default, so it now gives bit/s too.
- **Scale.** Network rates in bit/s are decimal, by the convention of every link speed (`format_link_speed` already writes `Mbps` with a 1000 step). One bit/s value is `bytes_per_s * 8`, and the steps are 1000: `kbit/s`, `Mbit/s`, `Gbit/s`, `Tbit/s` (tera added by the owner, 2026-12-08). This is the one exception to "Unidades sempre binárias" of the design package, and it is recorded in a new ADR 0015 and in the design README.
- **Tray letters.** The tray text is the number with one letter glued to it. Bytes use `K`, `M`, `G`. To keep bit/s and bytes apart in an icon that has no room for a unit word, bit/s uses the lowercase letters `k`, `m`, `g`, `t` (`12m` is 12 Mbit/s, `12M` is 12 MiB/s). The core writes the letter in `VtReading.unit_letter`; the shells already append it to the number, so the ABI does not change (no struct, size or offset change).
- **Long text.** In bit/s the long text is `kbit/s`, `Mbit/s`, `Gbit/s` or `Tbit/s`, with the number format of the locale and the existing precision rules (for example `850 kbit/s`, `12,4 Mbit/s`, `1,2 Gbit/s`). Maximum 19 bytes, as always. For `auto`, `kib` and `mib` the long text does not change.
- **Overflow.** As in the byte units, a number above 999 moves up to the next letter and never loses a digit. In bit/s it stays in bit/s (1000 kbit/s reads `1m`), not in bytes.
- **Panels.** The Network panel (hero, rows, per-process list, totals) is out of scope: it keeps its binary byte texts. The unit option has always been about the indicator. The Notes list this as a follow-up the owner may want.

## Relevant Files

Core (Rust):

- `crates/vitalis-core/src/settings.rs` — `NetUnit` (add `Bit`), `NetUnit::from_member` (`"bit"`), `clamp_unit` (keep `bit` on a network indicator, drop it elsewhere), `validate_unit` (accept `bit`), `default_indicator` (bit for the two network indicators), the doc comments of `IndicatorSetting.unit` and of `clamp` that list `kib`/`mib`.
- `crates/vitalis-core/src/format.rs` — `net_tray_in` (the `Bit` unit and its letters), a new bit/s long-text function next to `format_rate`, constants for the lowercase letters, unit tests.
- `crates/vitalis-core/src/frame.rs` — `publish` passes `shown.net_unit` to the long text for `Unit::BytesPerS`; `net_unit_of` and the tests that build settings and expect the byte long text (`net_down_reading`, lines about 1730 to 1830).
- `crates/vitalis-core/tests/settings_migration.rs` — tests at 1230 to 1316 (`net_unit_*`): "absent by default" becomes "bit by default on a fresh file, absent on an old file"; `bit` round trip; `auto` still stored as absent.
- `crates/vitalis-core/tests/settings_restore.rs` — uses `unit: kib` at line 46; add the restore-to-bit case.
- `crates/vitalis-core/tests/ffi_contract.rs` (line ~1140) — the frame text of `net.down` goes through the default settings; it now reads in bit/s. Update the expected text.
- `crates/vitalis-core/tests/header_contract.rs` — must still pass unchanged (no ABI change).
- `include/vitalis_core.h` (line 75) and `api.md` (lines 118 and 125, the `unit` member in the settings section and the `not_supported` row at 409) — comment and text only.

Windows shell:

- `native/windows/Platform/IndicatorsRowModel.h` and `.cpp` — `RateUnit` (add `Bit`), `kRateUnitChoices`, `RateUnitValue`, `RateUnitOf`, `RowTexts::rateUnitNames[3]` to `[4]`, `RateUnitNameOf`.
- `native/windows/VitalisSettings/IndicatorsPage.xaml.cpp` — `kRateUnitNames` (add the bit/s name), the ComboBox build (about 807 to 834), the code that reads `view.unit` (542, 599).
- `native/windows/VitalisSettings/IndicatorsModel.cpp` (lines 170 to 180) and `IndicatorsModel.h` (line 49) — the tray preview of the rate: a bit/s sample with a lowercase letter; the comment of the `unit` field.
- `native/windows/Platform/PixelMaster.cpp` (`IsNetUnit`, line 83), `PixelMasterData.h` (generated, `kLetters3x5Symbols`, `kDigits4x7Symbols`) — the crisp tray draws only `K`, `M`, `G`; it needs `k`, `m`, `g`.
- `native/windows/Platform/TrayModel.cpp` (line 229) — appends `unit_letter` as is; check that nothing upper-cases it.
- `native/windows/Strings/pt-BR/Settings.Indicators.resw` and `native/windows/Strings/en-US/Settings.Indicators.resw` — the unit name `settings.indicators.unit.bit` and the text of `settings.indicators.rate.unit.description`.
- `native/windows/Tests/indicators_row_model_tests.cpp`, `tray_model_tests.cpp`, `chart_readout_tests.cpp` and the pixel master tests — new cases for the bit unit and the lowercase glyphs.
- `tools/gen-assets/data/net-glyphs.json` and `tools/gen-assets/src/net_glyphs.rs` — the glyph source and the generator of `PixelMasterData.h` (symbol strings at lines 32 and 42, and the tests at 594 to 600).

macOS shell:

- `native/macos/Vitalis/Settings/SettingsCatalog.swift` — `NetUnitChoice` (add `bit`), `Sample` (a bit/s value for the two network indicators, lines 189 to 203), `PreviewReading.make` (lines 270 to 278: the preview letter and long text).
- `native/macos/Vitalis/Settings/SettingsModel.swift` — `restoreIndicator` (line 421 writes `unit` as nil; it must write `bit`), the comment at 409, the fused net row (lines 121 to 150) that takes the unit of the visible item.
- `native/macos/Vitalis/Settings/MenuBarPage.swift` (lines 487 to 495) — the unit picker lists `NetUnitChoice.allCases`, so the new case appears; check the label key.
- `native/macos/Vitalis/CoreBridge.swift` (line 480) — the doc comment of the `unit` member; the `unitLetter` handling at 236 already carries any ASCII byte.
- `native/macos/Vitalis/pt-BR.lproj/Settings.strings` and `en-US.lproj/Settings.strings` — `settings.indicators.unit.bit` and `settings.indicators.rate.unit.description`.
- `native/macos/Tests/SettingsModelTests.swift` (367 to 377), `StatusItemsTests.swift`, `MenuBarRendererTests.swift`, `SettingsRulesTests.swift`, `CoreBridgeTests.swift` — new and updated cases.

Docs and design:

- `design/vitalis-design-system/README.md` (line 35: the network letters; line 61: "Unidades sempre binárias") — the bit/s exception and the lowercase letters, in pt-BR as the file is.
- `design/vitalis-design-system/components/MenuBarItems/`, `WindowsTray/`, `ModuleSettings/`, `WindowsSettings/` and `MacSettings/` (`README.md` and `preview.html` where they list the units or draw the letters) — the unit list and the sample letters. The generated token files are not touched.
- `docs/user-guide.md` (lines 96 to 98 and the Settings rows about the unit) — the new unit, the lowercase letters, the new default and that existing installs keep automatic.
- `CHANGELOG.md` — one line under `## Unreleased`, and edit the line "Network unit option: automatic, KiB or MiB…" to include bit/s.
- `adr/` — the numbering continues at `0015`.

### New Files

- `adr/0015-network-rates-in-bits.md` — records: bit/s as a tray unit, decimal steps, lowercase letters `k`, `m`, `g`, long text in `kbit/s`/`Mbit/s`/`Gbit/s`, the default for new installs only, the exception to the binary-units rule of the design package, and that the panels are out of scope. Format: the same as `adr/0014-macos-menu-bar-layer-presentation.md`.

## Step by Step Tasks

Write each test before the code it checks and see it fail first (AGENTS.md). Per the owner's standing rules, edits go to Haiku agents with mechanical briefings and the orchestrator verifies; tests and builds run once at the end (Validation Commands).

### 1. Core tests first

- In `crates/vitalis-core/src/format.rs` tests: `net_tray_in(x, NetUnit::Bit)` — 0 B/s gives `("0", b'k')`; 125 B/s (1000 bit/s) gives `("1", b'k')`; 12_500 B/s gives `("100", b'k')`; 1_250_000 B/s (10 Mbit/s) gives `("10", b'm')`; a value of 999.4 kbit/s stays `k`; 1000 kbit/s moves to `("1", b'm')`; above 999 Tbit/s the number stays 999 with `t`; negative gives 0; NaN and infinity give `—` with `k`. Add the long-text cases: `850 kbit/s`, `12,4 Mbit/s` (pt-BR) and `12.4 Mbit/s` (en-US), `1,2 Gbit/s`, and a check that no text exceeds 19 bytes.
- In `crates/vitalis-core/src/frame.rs` tests: `net_down_reading(Some("bit"), …)` gives the lowercase letter and the bit/s long text; `Some("kib")`, `Some("mib")` and absent keep their current texts.
- In `crates/vitalis-core/tests/settings_migration.rs`: a fresh `default_settings()` has `unit == Some("bit")` on `net.down` and `net.up` and `None` elsewhere; a loaded file without `unit` keeps it absent and its reading stays automatic; `bit` is accepted by a patch on both network indicators and rejected on `cpu` with `not_supported`; `bit` on `cpu` is dropped on load; `auto` is still stored as absent and survives a round trip as automatic (not turned back into bit).
- In `crates/vitalis-core/tests/settings_restore.rs`: restoring the indicators gives bit again after the user chose `auto`.

### 2. Core implementation

- `settings.rs`: add `NetUnit::Bit`, `from_member("bit")`, accept it in `clamp_unit` and `validate_unit`, set the default in `default_indicator` for `net.down` and `net.up` only, and update the doc comments that name the accepted values. The struct default (`IndicatorSetting::default`) stays `unit: None`.
- `format.rs`: add the bit/s tray function (value times 8, divide by 1000, letters `k`, `m`, `g`, round to a whole number, move up above 999) and the bit/s long text; wire `NetUnit::Bit` into `net_tray_in`. Keep the comments in en-US.
- `frame.rs`: in `publish`, build the long text with the bit/s function when `unit == Unit::BytesPerS` and `shown.net_unit == NetUnit::Bit`; keep `long_text(unit, value, locale)` for every other case. Confirm `differs()` already sees the change through `unit_letter` and `tray_text`.
- `include/vitalis_core.h` and `api.md`: say `K`, `M`, `G` for bytes and `k`, `m`, `g` for bit/s; document the `bit` value of `unit` and the new default of a fresh file.
- Update the existing tests that expected the byte text from the default settings (`ffi_contract.rs` and any other test that builds a frame from `default_settings()`): they now read in bit/s, or they set `unit` to `auto` explicitly when the byte text is what they check.

### 3. Windows pixel font

- Add the lowercase `k`, `m` and `g` to `tools/gen-assets/data/net-glyphs.json` in both sets (3 x 5 letters and 4 x 7 digits), update the symbol strings and the tests in `tools/gen-assets/src/net_glyphs.rs`, and regenerate `native/windows/Platform/PixelMasterData.h` with the generator (never by hand). The glyphs must stay legible next to `K`, `M`, `G` at 16 px (a lowercase glyph has a shorter body than its capital; draw them on the same cell grid as the existing set). Record the provenance in the JSON like the other glyphs and in `licenses/` only if a new source is used (these are drawn here, so only a note in the JSON).
- `PixelMaster.cpp`: `IsNetUnit` accepts `k`, `m`, `g`. Check the layout code that decides between three and four characters, since the letter count does not change.
- Add native tests for the new glyphs and for a bit/s tray text (`12m`, `850k`).

### 4. Windows settings

- `IndicatorsRowModel`: add `RateUnit::Bit` (append it after `Mib` in `kRateUnitChoices`, so the existing positions do not move), `"bit"` in `RateUnitValue` and `RateUnitOf`, grow `rateUnitNames` to four, and the row summary text for it.
- `IndicatorsPage.xaml.cpp`: add the name id to `kRateUnitNames` in the same order, and check that `PositionOfUnit` and the selection handler follow the new array.
- `IndicatorsModel.cpp` and `.h`: the preview for `bit` shows the sample in kbit/s or Mbit/s with the lowercase letter; update the comment of `unit`.
- Strings: `settings.indicators.unit.bit` is `bit/s` in both languages; update `settings.indicators.rate.unit.description` (en-US and pt-BR) so it no longer says only "KiB/s or MiB/s by the speed" for the automatic choice. Keep the tone of the package: short, no emoji, no exclamation mark. The Windows string ids (`IDS_…`) come from the resw build step; confirm how `Strings/` generates them and regenerate if the repository commits them.
- Native tests: `indicators_row_model_tests.cpp` gets the bit/s summary in both languages; `tray_model_tests.cpp` gets a lowercase letter case.
- Windows "Restore default" for the indicators comes from the core defaults; verify in `IndicatorsPage.xaml.cpp` (`ConfirmRestore`) that it does not clear `unit` locally. If it does, make it send the core default.

### 5. macOS settings

- `SettingsCatalog.swift`: `NetUnitChoice.bit` (raw value `"bit"`, written as the member), `Sample` gets a bit/s value for `net.down` and `net.up` consistent with the existing KiB sample (25 KiB/s is 204,8 kbit/s, so the sample reads `205k`; 181 KiB/s is `1,5 Mbit/s`, that is `1m` in the tray with whole-number rounding; the implementer picks round sample numbers and keeps both rows plausible), and `PreviewReading.make` builds the preview letter (`k` or `m`) and the long text (`kbit/s` or `Mbit/s`).
- `SettingsModel.swift`: `restoreIndicator` writes `bit` for a rate instead of clearing the member; fix the comment. Check the fused net row (`entry.unit` mapping) keeps working when the two indicators disagree: the visible one wins, as today.
- `MenuBarPage.swift`: the picker iterates `allCases`; check the order shown (Automatic, KiB/s, MiB/s, bit/s) and the description text.
- Strings in both `.strings` files and the parity script.
- Swift tests: `SettingsModelTests.testTheNetworkUnitIsWrittenAndAutomaticRemovesTheMember` stays as is (auto removes the member); add `bit` written, restore writes `bit`, and the preview of `bit`. Check `StatusItemsTests` and `MenuBarRendererTests` for fixtures that assume `K`.
- The menu bar renderer draws the letter as part of the text; confirm a lowercase letter renders (no uppercase transform) and that the golden test of the menu bar (`tools/tests/test-menubar-renderer.sh`) is unaffected or updated on purpose.

### 6. Docs, design package and ADR

- Write `adr/0015-network-rates-in-bits.md` (decision, why decimal and lowercase, default for new installs only, panels out of scope, trade-offs, the Windows font cost).
- Edit `design/vitalis-design-system/README.md` lines 35 and 61, and the component READMEs and previews that list the units: bit/s is decimal, with `k`, `m`, `g` in the tray and `kbit/s`, `Mbit/s`, `Gbit/s` in text; bytes stay binary. The README wins over the components, so edit it first.
- Edit `docs/user-guide.md` and `CHANGELOG.md` (`## Unreleased`). The wording says what is built and does not claim any hardware result.
- `AGENTS.md` does not change.

### 7. Run the Validation Commands

Run everything once, at the end. Report each command with its result. Windows items that cannot run on this Mac are reported as Not run, never as Pass.

## Validation Commands

On this Mac (Apple Silicon, see the toolchain memory for `PATH` and `DEVELOPER_DIR`):

- `cargo fmt --all -- --check`
- `cargo clippy --workspace --all-targets --locked -- -D warnings`
- `cargo test --workspace --all-targets --locked` (includes `header_contract`, `settings_migration`, `settings_restore`, `ffi_contract`, the `format` and `frame` unit tests and the version consistency test)
- `cargo test --locked -p vitalis-gen-assets` (the exact package name is in `tools/gen-assets/Cargo.toml`; this runs the generator tests) and, to prove `PixelMasterData.h` is the generator's output, run the generator and `git diff --exit-code native/windows/Platform/PixelMasterData.h`
- `tools/tests/test-strings-parity.sh`
- `tools/tests/test-menubar-renderer.sh`
- `scripts/build-macos.sh --test`

On the Windows development machine (Not run from this Mac; report as Not run until it runs there):

- `scripts/build-windows.ps1` (MSBuild at warning level 4 with warnings as errors in `native/windows/Platform`, then `tests.exe`)

Hands-on checks that stay "Not run" in the validation records until someone runs them on hardware: the bit/s tray text on a real Windows tray at 100% and 200% scale, and on the Mac menu bar; a first run with no `settings.json` shows bit/s; an existing `settings.json` without `unit` still shows KiB/s, MiB/s and GiB/s.

## Notes

- **Existing installs are not migrated.** An absent `unit` has meant automatic since the option was added, and the loader still reads it that way. Only a missing `settings.json` (or Restore default) gives bit/s. Changing existing users would need a schema bump and a migration, which the request does not ask for.
- **Lowercase letters are the plan's own decision** (the request only says the unit must show in the indicator text). Capital `K`, `M`, `G` are already bytes, and an icon has no room for `bit`. If the owner prefers another mark (for example `b` after the letter, or capital `M`/`G` with a lowercase `k` as in SI), only the letters in `format.rs`, the font glyphs and the ADR change.
- **Decimal against binary.** Link speeds and ISP plans are in decimal bit/s, so 1 Mbit/s here is 1 000 000 bit/s, the same convention as the `Mbps` of the link speed in the Network panel. Bytes keep the binary rule.
- **Cost.** Lightness first: the change adds one multiplication and a different divisor to a path that already runs once per tick per network indicator, with no new allocation beyond the text and no new timer, thread or request. The only runtime cost beyond that is three more glyphs in a constant table.
- **Panels follow-up.** The Network panel still shows KiB/s, MiB/s. With bit/s as the default tray unit, a user will see `12m` in the icon and bytes in the panel. Aligning the panel texts is a separate change that touches many texts and tests; say so if it is wanted.
- The Windows font change and the WinUI settings code cannot be built or run on this Mac. They are written from the existing patterns and verified only by the Windows build on the Windows machine.
- Commits follow the repository rules: one commit per concern is fine (`feat(core): Add the bit/s network unit`, `feat(windows): …`, `feat(macos): …`); commits are made only when the owner asks.

## Implementation status (2026-12-08)

Steps 1 to 6 are implemented. Step 7 ran on the Mac: `cargo fmt --check`, `cargo clippy -D warnings`, `cargo test --workspace --all-targets --locked` (1124 passed, 0 failed), `gen-assets --check`, `tools/tests/test-strings-parity.sh`, `tools/tests/test-menubar-renderer.sh` and `scripts/build-macos.sh --test` all pass. The Windows build and native tests (`scripts/build-windows.ps1`) are Not run. The owner added the tera scale (`t`, `Tbit/s`) during the run. Two compile errors from the earlier uncommitted menu bar CPU chore (`MenuBarRenderer.swift:310`, `MenuBarRendererTests.swift:1162`) were fixed to let the macOS tests build.
