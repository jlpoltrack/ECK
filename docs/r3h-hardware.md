[ECK docs](overview.md)

# Realforce R3 Hybrid US TKL hardware (`R3HD11`, wired USB port)

Hardware analysis of the Topre Realforce R3 Hybrid US TKL (`R3HD11`, model tag `R3HD####`), read from the official archived stock firmware images `R3HD_verA017.rfb` (2025-02-14, SHA-256 `415637163af6fb112d0dfb982a3e08a09fd678cda975542570e28f4d7453267f`) and `R3HD_verA014.rfb` (SHA-256 `c53dbf855a2e89bea0794533135be9e92fde063e704740abcce94919e2fdb153`).

Facts marked **static/emulated** come from Capstone disassembly and Unicorn emulation of `R3HD_verA017.rfb`. Items marked **unverified on bench** have not yet been tested on a physical `R3HD11` keyboard.

## MCU, radio, memory and firmware container

| Item | Value | Source |
| --- | --- | --- |
| Main MCU | `STM32L072` (LQFP64, 128 KB flash, 20 KB SRAM, 6 KB data EEPROM; IRQ table 48 entries with reserved zero slots 19 and 30) | static |
| Radio MCU | Nordic `nRF52832` (64 KB RAM, `SP = 0x20010000`) running S132 SoftDevice (`magic = 0x51B1E5DB`, `ver = 132`, `fwid = 0x00A8`) + 64 KB app at `0x00026000` | static |
| Bank 1 | Topre updater / bootloader (`0x08000000–0x0800FFFF`), vendor commands `0xE0–0xE7` | static (inferred same as R3S/HHKB Hybrid) |
| Bank 2 | Application at `0x08010000` (64 KB); stock A0.17 uses `65,284` B (only `252` B free) | static |
| USB identity (stock) | VID `0x0853`, PID `0x0303` (`REALFORCE HYBRID US TKL`, `model_id = 3`) | static/emulated |
| Hardware strap | `PB0` input: `1` = Hybrid (`R3H*`, pin table 0 at `0x0801DE3C`), `0` = Wired (`R3U*`/`R3S*`, pin table 1 at `0x0801DF5C`) | static (`0x08017394`) |

### Container layout (`R3HD_verA017.rfb`, `282,672` bytes = `0x45030`)

Identical to the HHKB Hybrid `.hfb` container (`tools/make_hfb.py`), except for the 16-byte Topre trailer (`8B model + 4B version + 4B 0xFF`, vs PFU's `6B model + 4B version + 6B 0xFF`):

| Offset | Size | Contents |
| --- | --- | --- |
| `0x00000` | 2 | Outer `CRC-16/MCRF4XX` (LE) over `[0x00002 .. end]` (`0x4779` verified) |
| `0x00002` | 2 | Inner `CRC-16/MCRF4XX` (LE) over STM32 Bank 2 `[0x00004 .. 0x10004]` (`0x5305` verified) |
| `0x00004` | `0x10000` (64 KB) | Unencrypted STM32L072 Bank 2 application image (`0x08010000`) |
| `0x10004` | 12 | `0xFF` padding |
| `0x10010` | 16 | Plain MD5 digest of `[0x10020 .. 0x45020]` (`6c3c4030049f25ed4f706cc48b60baf0` verified) |
| `0x10020` | `0x25000` (148 KB) | nRF52 S132 SoftDevice (`0x00001000..0x00026000`) |
| `0x35020` | `0x10000` (64 KB) | nRF52 BLE application (`0x00026000..0x00036000`); byte-identical between A0.14 and A0.17 |
| `0x45020` | 16 | Trailer: `R3HD####` (8 B), BCD version `0a 00 01 07` = A0.17 (4 B), `0xFF` × 4 |

No cryptographic signature is present; Topre's updater verifies CRC-16 and MD5.

## Pin map (Hybrid table 0, `0x0801DE3C`)

The stock firmware selects Table 0 (`0x0801DE3C`, 36 slots × 8 bytes) when `model_id < 6` (`R3H*` Hybrid models). Every slot below was verified from disassembly and Unicorn emulation (`PB0 = 1`, EEPROM model `R3HD11`):

| Table offset | Pin | Function | Polarity / Notes |
| --- | --- | --- | --- |
| `+0x000` | `PB8` | USB VBUS detect | Input, active LOW (`0` = USB plugged in; `0x0801DAA0`) |
| `+0x008` | `PA10` | Physical power button | Input, active LOW (`0` = pressed; `0x0801B048`) |
| `+0x010..0x038` | `PA0..PA5` | Matrix drive lines (rows 0–5) | Output, idle HIGH during scan, selected row driven LOW (`0x08019158`) |
| `+0x040..0x048` | `PA6..PA7` | Matrix drive lines (rows 6–7) | Unused on TKL (kept idle LOW between scans, HIGH during scan) |
| `+0x050..0x060` | `PC14, PC15, PC0` | Analog mux address bits 0, 1, 2 | Output (`0x0801954E..0x080195E8`, mask `0xC001`) |
| `+0x068` | `PC1` | Mux 1 enable (columns 0–7) | Output, active LOW (`0x08018FD8`) |
| `+0x070` | `PC2` | Mux 2 enable (columns 8–15) | Output, active LOW (`0x0801903C`) |
| `+0x078` | `PA8` | Sample control gate (`PIN_CTRL`) | Output, same role as R3S `PC11` (`0x080190B6`, `0x08019190`) |
| `+0x080` | `PA9` | Peak-hold discharge (`PIN_DISCHARGE`) | Output, same role as R3S `PC5` (`0x080190A0`, `0x0801910A`) |
| `+0x088` | `PC13` | Analog front-end supply (`PIN_AFE_POWER`) | Output, driven HIGH at scan engine start (`0x080198BE`), LOW on sleep (`0x0801998A`) |
| `+0x090` | `PC5` | Capacitive sense input | Analog `ADC_IN15` (`CHSELR = 1 << 15`, `SMPR = 0` = 1.5 cycles; `0x08016114`) |
| `+0x098` | `PB9` | Indicator LED rail enable | Output, active HIGH (`0x08019B48`) |
| `+0x0A0` | `PB2` | Indicator LED Red | Output, active HIGH (`bit 2` = `0x4`; verified from APC 3.0 mm red `0x0401` at `0x080183C0`) |
| `+0x0A8` | `PB10` | Indicator LED Green | Output, active HIGH (`bit 1` = `0x2`; APC 1.5 mm green `0x0201` at `0x08018390`) |
| `+0x0B0` | `PB11` | Indicator LED Blue | Output, active HIGH (`bit 0` = `0x1`; APC 0.8 mm blue `0x0101` at `0x08018376`) |
| `+0x0B8..0x0D0` | `PB12..PB15` | Indicator LED select 0–3 | Output, active HIGH: `PB12` Num, `PB13` Caps, `PB14` Scroll, `PB15` Mode/Simple (`0x08019B82`) |
| `+0x0D8` | `PC3` | Battery voltage ADC | Analog `ADC_IN13` (`0x080182C2`) |
| `+0x0E0..0x0F0` | `PB3, PB4, PB5` | `SPI1` SCK / MISO / MOSI to nRF52832 | AF0 (`0x0801C7D4`) |
| `+0x0F8` | `PA15` | nRF52 SPI chip select (`CS`) | Output, active LOW, idle HIGH (`0x0801CBEA`) |
| `+0x100` | `PC10` | nRF52 reset / wake control | Output (`0x0801CB8C`) |
| `+0x108` | `PC11` | nRF52 control / IRQ | Output/control |
| `+0x110` | `PC12` | nRF52 ready handshake | Input, polled HIGH (`0x0801CA90`) |
| `+0x118` | `PB7` | nRF52 busy / status | Input, polled LOW (`0x0801CAD0`) |

> **Important difference from R3S (`R3SD13`):** Almost every matrix, ADC, and LED pin differs between R3S (wired-only PCB) and R3HD (Hybrid PCB). Never flash an `eck_r3s.rfb` image onto an `R3HD11`.

## Key scan sequence and timing

The per-key sensing sequence at `0x08018FD0` is identical to the R3S, using Table 0 pins:

1. Start scan: `PA0..PA7` HIGH (unselected), `PA8` HIGH, `PC13` HIGH (kept ON during active USB operation).
2. Select mux: `PC1` LOW / `PC2` HIGH for columns `0..7`; `PC1` HIGH / `PC2` LOW for columns `8..15`.
3. Per key `(col, row)` (stock wired mode runs at 16 MHz; bench-verified on `R3HD11`):
   - Set `PA9` (discharge) and `PA8` (ctrl) HIGH; write mux channel `(col & 7)` to `PC14` (bit 0), `PC15` (bit 1), `PC0` (bit 2).
   - Settle wait: stock loop count `0x23` (35 iterations × 6 cycles @ 16 MHz ≈ `13.1 µs` → `R3H_SETTLE_US = 14`).
   - Drive `PA9` LOW, then drive selected row `PA[row]` LOW.
   - Strobe wait: stock loop count `5` (≈ `1.9 µs` → `R3H_STROBE_US = 2`).
   - Drive `PA8` LOW.
   - Sample wait: stock loop count `0x17` (23 iterations ≈ `8.6 µs` → `R3H_SAMPLE_US = 9`).
   - Convert `ADC_IN15` (`PC5`, `SMPR = 0`, `CFGR2 = PCLK/2`).
   - Drive rows `PA0..PA7` HIGH, `PA9` HIGH, `PA8` HIGH to start the next key's discharge.
4. Between scans: keep `PA0..PA7`, `PA8`, `PA9`, and `PC13` HIGH (matching stock, which only runs `0x08019950` on sleep). Dropping the rows low between scans caused a 0→3.3V step transient on `col 0, row 0` (`3509` counts); keeping them high gave `578..888` rest across all 87 keys with `1` count median peak-to-peak noise (`4` max) and `2.73 ms` full scan (`250 Hz`, 0 missed scans in steady state).

## Matrix layout (`0x0801E0FC`, US TKL 87 keys)

Layout table `0x0801E0FC` (`model_id = 3`) maps `index = col * 8 + row` to IBM key numbers, paired with the default US TKL keymap at `0x0801EC14` (all 87 keys populated across rows `0..5` and columns `0..15`). Unlike the R3S default keymap (which puts `App/Menu` between `RAlt` and `Fn`), the R3HD stock table maps IBM key 69 at `{row=5, col=12}` to `K_RGUI` (`0xE7`).

## EEPROM map (`0x08080000–0x080817FF`)

Verified from a live `R3HD11` stock EEPROM dump (`backups/r3hd-stock-dump/eeprom.bin`, 6,144 B):
- `0x000–0x47F`: model ID (`R3HD11`), serial/config headers, and Topre factory/APC tables.
- `0x500–0xBFF`: stock APC per-key scenes, LED settings, and keymaps.
- `0x17C0–0x17FF`: BT slot log (`0x17C0–0x17DF`), Bank 2 CRC-16 tag at `0x17E0` (high halfword `0x17E2`, verified live: `0x2871` matched `dfu_jump_r3h.rfb` Bank 2 CRC), updater/init flags (`0x17E4–0x17E8`).

All three ECK records fit cleanly inside the completely zero `0x0C00–0x17BF` (3,008 B) region so zero stock bytes are touched:
- `0x08080C00` (`408` B, `0x0C00–0x0D97`): ECK settings and per-key calibration (`EEPROM_SETTINGS_ADDR`)
- `0x08080DA0–0x08080EDF` (`312` B used / `320` B reserved): Vial dynamic entries (`EEPROM_VIAL_ADDR`)
- `0x08080EE0–0x080817BF` (`2,192` B used / `2,272` B reserved, `384` B macro buffer): two alternating VIA keymap + macro slots (`EEPROM_KEYMAP_SLOTS_ADDR`)

## Open / unverified-on-bench items

- **Physical bench bring-up (unverified on bench):** ADC rest/full-press swing on `PC5` (`ADC_IN15`), scan timing noise tuning (`R3H_SETTLE_US` / `R3H_SAMPLE_US`), and exact LED brightness/colour check on `PB9` + `PB2/10/11` + `PB12..15`.
- **ST ROM DFU entry & Bank 1 updater (unverified on bench):** `rom_dfu_known()` checks ST bootloader ID `0x447` addresses in system memory (`0x1FF00000`), which should match the STM32L072 silicon used on HHKB Hybrid and R3S, but must be confirmed with a read-only backup before committing ECK permanently.
- **Bluetooth / nRF52 port (deferred to Phase 2):** The current `r3h` variant targets **USB wired mode** with the nRF52 held idle (`PA15` HIGH, `PC10` LOW) and keeps the stock 217 KB nRF52 section inside `.rfb` packages. Adding BLE later requires reversing the nRF52832-side `SPIS0` pin assignment and building `nrf52/` with `nRF5_SDK_17.1.1`.
