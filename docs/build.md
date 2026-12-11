[ECK docs](overview.md)

# Build

Run from the repository root. Output goes to `build/<variant>/`: `eck_<variant>.elf`, `.bin` (raw Bank 2 image) and `.hfb` (PFU update container). Building does not flash.

```bash
./build.sh hybrid    # build/hybrid/eck_hybrid.{bin,hfb}
./build.sh classic   # build/classic/eck_classic.{bin,hfb}
./build.sh type_s    # build/type_s/eck_type_s.{bin,hfb}
./build.sh hybrid_jis   # build/hybrid_jis/eck_hybrid_jis.{bin,hfb}: JIS (docs/models.md#jis)
./build.sh type_s_jis   # build/type_s_jis/eck_type_s_jis.{bin,hfb}
./build.sh r3s       # build/r3s/eck_r3s.{bin,rfb} (Realforce R3S; flash with tools/r3s/r3s_backup.py flash)
```

- `-c` cleans first (including `nrf52/_build` and `nrf52/_build_jis`).
- Vial is on by default; `cmake -DECK_VIAL=OFF` builds VIA-only ([Vial](vial.md)).
- `-d A,B` adds bench options: `ECK_ADC_DIAGNOSTICS` (per-key readings over VIA for `tools/bench/key_depth.py`), `ECK_SCAN_DIAGNOSTICS` (scan timing counters, shown by the Polling Rate Monitor), `HHKB_HYBRID_TEST_CMD` (bridge commands over SWD for `tools/bench/hybrid_cmd.py`).
- The Hybrid build first builds the nRF52 app (`nrf52/`) and packs it with Nordic's S132 v7.2.0 SoftDevice from the nRF5 SDK 17.1.1 (`$NRF5_SDK_ROOT`, else `../../SDKs/` or `../`); without the SDK only the `.bin` is built.
- Classic and Type-S share one image; only the `.hfb` model ID and version differ.
- Builds are warning-free with `-Wall -Wextra`.
- `tools/static_analysis.py [variant ...]` runs cppcheck and clang-tidy (checks in `.clang-tidy`) on ECK's own STM32 sources of each built variant, not `vendor/` or the FreeRTOS port; CI runs it after the builds and fails on any finding. It needs cppcheck 2.22.0 on PATH (CI builds that version; older ones report false alarms) and fetches the pinned clang-tidy 23.1.6 through `uvx` (`CLANG_TIDY` overrides). A false alarm gets an inline suppression with its reason (`// cppcheck-suppress id ; why`, `// NOLINT(check): why`). The nRF52 app isn't covered.
- `build/compile_commands.json` links to the last variant built, for clangd and IDEs.
- Board-specific code lives in `stm32/boards/<board>/`: `board_config.h` (name, matrix, layout, EEPROM map), `default_keymap.h`, the matrix scan driver and board-only modules. `CMakeLists.txt` picks the board (`r3s` for the Realforce R3S, `hhkb` otherwise); shared code reaches board hardware through `board.h`, `board_init.h` and `ec/matrix_scan.h`; shared settings are in `stm32/platform/config.h`.
- `tools/build_hashes.sh <source> <out>` builds every variant with a fixed version string and prints the hashes, to show a refactor leaves the binaries unchanged.

Everything else (Rapid Trigger, calibration, LEDs, hold-tap timing) is a runtime VIA setting; scan rates are fixed.

## HFB container

A Classic `.hfb` is 65,570 bytes (the Hybrid's adds the nRF52 image, [Hybrid hardware](hybrid-hardware.md#hfb-container)):

| Offset | Content |
| --- | --- |
| `0x00000` | Outer CRC-16/MCRF4XX of the rest of the file, little-endian |
| `0x00002` | Inner CRC-16/MCRF4XX of the 64 KB payload |
| `0x00004` | Bank 2 image (linked at `0x08010000`), padded with `0xFF` to 65,536 bytes |
| `0x10004` | 14 × `0xFF`, model ID (6 ASCII), BCD version (4), 6 × `0xFF` |

Both CRCs: reflected polynomial `0x8408`, initial `0xFFFF`, no final XOR.

| | Classic | Classic Type-S | Hybrid |
| --- | --- | --- | --- |
| Model ID | `AHHX01` | `AHHS01` | `AHUX01` |
| ECK version | A4.50 | A8.50 | A0.48 |

`tools/make_hfb.py` sets these and the CRCs; by hand: `--model AHHX01 --version A4.50`.

## Flash and RAM usage

Bank 2 holds 65,536 bytes; the STM32L072 has 20,480 bytes of RAM. At v0.10.3 (2026-12-07; Vial adds ~6.3 KB and 1,544 bytes to each: [Vial](vial.md#size)):

| Variant | Bank 2 image | RAM at link time |
| --- | --- | --- |
| Hybrid | 54,136 bytes (82.6 %) | 16,080 bytes (78.5 %) |
| Classic, Type-S | 42,932 bytes (65.5 %) | 14,776 bytes (72.1 %) |
| Realforce R3S | 43,536 bytes (66.4 %) | 17,560 bytes (85.7 %) |

RAM is the static layout (RAM code, `.data`, `.bss` with all task stacks; FreeRTOS has no heap) plus the 1 KB reserved for the interrupt stack (static worst case ~720 B, [bench.md](bench.md#stack-sizes)). That stack grows down from the top of RAM into everything unused (3 KB+ more); task stacks are fixed arrays in `.bss`, sized from `tools/stack_depth.py` worst cases.

## CI and releases

[CI](../.github/workflows/ci.yml) runs on every push and pull request (except pushes that change only docs, Markdown or images) with the Arm GNU Toolchain 15.3.Rel2 (SHA-256 pinned, cached), the same compiler as bench builds: host tests, then clean builds of the three ANSI HHKB variants (fetching the nRF5 SDK, SHA-256 checked, so the Hybrid `.hfb` is built), the two JIS variants, the R3S and the boot stub (`make -C stm32/boot`). Each run uploads the Hybrid images and the JIS images (with `via_jis.json`) as artifacts.

A `v*` tag also publishes a GitHub release with the three ANSI `.hfb` files, the two JIS `.hfb` files and `via_jis.json`, `via.json`, the R3S `.rfb` and `r3s_via.json`, `hybrid_boot.bin`, `LICENSE`, `THIRD_PARTY_NOTICES.md` and `eck-web-flasher-<tag>.zip` (the web flasher with those images, built by `tools/web_bundle.sh`; serve it with e.g. `python3 -m http.server`). `.github/workflows/pages.yml` then publishes the web flasher with that release's images to <https://jlpoltrack.github.io/ECK/>; run it from the Actions tab to republish.
