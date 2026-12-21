# Open items

Everything not done yet, by what it waits on. Delete an item when it's done. Reviewed for every release (up to v0.10.3).

## Planned work

- **R3S recovery check before the scheduler starts** (review, 2026-11-21): reading Esc and Caps Lock in `eck_matrix_hardware_init` would cover a build that faults after start-up; today the check needs the scheduler, 24 scans and a keyboard-task tick (as the 15 s timeout before it needed the scheduler).
- **Vial desktop over Bluetooth** (owner's call): it finds keyboards by the `vial:f64c2b3c-` serial, which reads empty over Bluetooth. A Device Information Service serial might reach hidapi (untested), but inserting it moves the GATT handles, so every paired host would have to re-pair once ([VIA over Bluetooth](hybrid-port.md#bluetooth)).
- **A torn settings magic word strands the area** (v0.10.1 review): power lost while the one magic word is written (first save) or erased (reset) can leave an unknown magic, which the storage guard refuses for good. Possible hardening: accept a magic whose bits are a subset of HKCE's when the rest of the area is zero.
- **A bond's stored GATT data that no longer applies is silent** (review, 2026-11-26): `nrf52/main.c` ignores `PM_EVT_LOCAL_DB_CACHE_APPLY_FAILED`, so a host left unsubscribed after a GATT change looks connected but gets no keys. Showing it (e.g. the host-rejected blinks) would make that failure visible. Enabling Service Changed stopped Bluetooth typing on the Mac even after re-pairing (cause unproven).

## Checks that need hands, a browser or other hardware

- **JIS at 1000 Hz** (branch `jis-1khz-scan`, 2026-12-07): the v0.10.3 JIS scan (942-977 µs, PR #8) fits 1 kHz but leaves the keyboard and USB tasks ~2-5 % of the CPU (JIS build on the ANSI Hybrid at 1 kHz: VIA 149 samples in 8 s against ANSI's 387, 4 missed slots in 5 s). The branch starts each key's C57 discharge at the previous row's release (DMK's USB order) and readies the ADC during the row settle; `HHKB_DISCHARGE_US` sets release to strobe (was ~4 µs). ANSI Hybrid at 4/3/2 µs: whole scan 806 → ~770/715/660 µs, rest sd 2.79 → 2.58/2.43/2.37, rest readings −9/−46/−72 counts; JIS build at 3/2 µs: 804-828/790-813 µs, no missed slots, VIA 241/283. Next: full-press readings at 3 and 2 µs against today's firmware on the owner's Hybrid (`key_depth.py press`, owner presses every key, ~40 s per build), pick the shortest discharge whose presses stay clear of the factory thresholds, then the release checks, the docs (`docs/bench.md`, [JIS](models.md#jis), scan-rate lines) and a JIS bench run by PR #8's user before any release.
- **Web flasher first install.** Everything else passed on the owner's Hybrid (2026-11-17). Installing over PFU firmware needs a keyboard on stock firmware.
- **Web flasher R3S tab in Chrome.** Its `eck.js` flows passed on the owner's R3S from Node (`tools/web_bench/bench.mjs`, 2026-11-20); the page's buttons, device dialogs and Recover firmware haven't been run in a browser.
- **usevia.app in VIA mode:** the HHKB Settings menu shows, including Reset all settings (`settings_reset_check.py` passes over USB, with the storage check since 2026-12-06), and the R3S's indicator colour and brightness. Without the browser, VIA's definition parser (`@the-via/reader`, npm) could check the `via.json` files; installing it needs the owner's permission.
- **By hand on the Hybrid:** shared holds with tap dance, combos, the System keys and a USB/Bluetooth switch while a key is held (MO overlap, Mod-Tap and one-shot Shift, Layer Lock, Layer Up/Down, macro Down/Up, TO and DF passed by hand, 2026-12-06); tap dance and combo timing; Rapid Trigger; DIP SW2, SW4 and SW6 (code review and host tests only); a key press waking the Mac with SW6 ON, and typing right after it wakes (the 50 Hz stage can't be watched over a suspended USB link; a USB power meter would show the drop).
- **Bluetooth, v0.7.2, needs other hosts:** Windows Swift Pair's pop-up; whether Windows, Linux or Android grant the 7.5 ms interval, and whether an iPhone or iPad accepts the request or keeps its first timing (7.5 ms is below Apple's 15 ms guideline; owner kept it, 2026-11-23) (VIA shows it; a Mac keeps 15 ms, latency 22, 2 s, tested 2026-11-23); the 5 orange blinks when a host rejects the keys (needs a host that lost its bond, e.g. Windows after "Remove device" while the keyboard keeps its bond). Reconnect after OFF tested: 0.74 s from USB enumeration (`tools/bench/ble_reconnect.py`).
- **VIA over Bluetooth on other hosts** (vial.rocks and usevia.app worked on the owner's Mac, 2026-11-26): Windows and Linux. Its battery cost (STM32 polls the nRF52 every 50 ms while a host is connected; estimated 10-30 µA on the 1.5 mA idle stage) needs a PPK2. Vial's 500 ms limit on a host that grants latency 30 at 15 ms (a first request could reply late, then shift later replies by one).
- **Bluetooth updates, untested paths** (v0.9.0): a host bonded without the passkey being refused VIA and updates; the fallback to the VIA channel (a host that can't write 244-byte reports); an abort mid-pull ending the STM32's pull; the low-battery refusal of Fn+Ctrl+U (needs batteries at level 2-3); Windows and Linux hosts (Windows' `hid_write` may use unacknowledged writes).
- **R3S tools on Linux** (2026-11-28): `r3s_backup.py`'s `find_r3s` (stock firmware) matches usage page `0xFF00`, which hidapi's Linux libusb backend reports as 0; it needs the R3S's vendor interface number as a fallback, as `hhkb_flasher.py` has for the Classic. Finding an R3S running ECK uses hidraw and should work (untested).
- **Chord key Alt** (v0.9.2, [PR #4](https://github.com/jlpoltrack/ECK/pull/4); its author tested a JIS Hybrid on Linux): the ANSI Hybrid, Windows (no menu bar after a chord), and the Classic (compile only).
- **Reset all settings on the R3S** (v0.10.1): shared code, run on the Hybrid only; `settings_reset_check.py` is Hybrid-only (it restores with `hybrid_update.py restore-eeprom`).
- **Empty battery while on** (v0.7.4): the 60 s shutdown at level 3 is host-tested only; checking it needs a supply lowered below ~1.94 V at the battery terminals, without USB.
- **Web flasher JIS** (v0.7.2): the JIS detection and layout check are host-tested (`web/eck.test.mjs`); a JIS keyboard has never run it (issue #2 installed with the Python tools).
- **Hybrid JIS, after the first run** ([issue #2](https://github.com/jlpoltrack/ECK/issues/2) covered keys, Bluetooth and VIA; [PR #8](https://github.com/jlpoltrack/ECK/pull/8) scan time and noise): battery life and sleep; live rest readings against the ANSI Hybrid's. Classic Type-S JIS: never run.

## Hardware unknowns

- **Hybrid:** what PA10 and PC9 connect to (stock never reads PA10 and holds PC9 low, so probably nothing that matters); [Hybrid hardware](hybrid-hardware.md#7-open-questions).
- **R3S:** the roles of PC5/PC11/PA1, a meter check of the SWD pads (marked from the owner's photo in [R3S hardware](r3s-hardware.md)), and the meaning of Topre's `0x600-0x6FF` EEPROM records (stock copies EEPROM `0x000-0xBFF` into RAM structures at start-up; the rest is mapped in [R3S hardware](r3s-hardware.md)).
- **R4 (not ported, no hardware):** Topre's updater checks, ST's ROM DFU reachability, nRF52 lock state and report map, several pin roles, scan timing; [R4 hardware](r4-hardware.md#open-questions).

## Not planned

- **ANSI Fn + A / S order:** the ANSI keymap keeps A = Volume Up, S = Volume Down; only the JIS keymap follows PFU's manuals (A = Down, S = Up, F = Eject) (owner, 2026-11-21).
- **USB VID/PID:** the test IDs stay (`CAFE:4010` HHKB, `4011` R3S, `4012` JIS; owner, 2026-11-21). The tools find keyboards by product string.
- **nRF52 link version check:** the STM32 never checks `BLE_LINK_VERSION`. The `.hfb` always packs matching firmware, and refusing a mismatched nRF52 would block the update that fixes it.

## Upstream reviews (aroum/dmk)

The owner's server reviews new DMK commits daily against ECK and opens one PR per day with new commits, its review kept
as `docs/upstream/<date>-dmk.md`: merging takes it in, closing drops it. A review's Deferred items stay in its file.
Kept for later from the reports before the PRs (2026-11-25 and 2026-11-28, both with nothing to port):

- **Calibration request slot** (DMK `cal_request.h`, 2026-11-25 report): not needed while calibration start and finish
  pause the scheduler, the matrix task outranks the USB task and the scan never blocks mid-scan; revisit if any changes.
- **CI check that `stm32/via/via_jis.json` matches `tools/make_jis_via_json.py`** (2026-11-28 report): regenerate, then
  `git diff --exit-code`. Low priority while `via.json` changes rarely.
- **JIS bottom row in VIA:** DMK draws a 2.5u Space with 0.25u gaps, ECK a 3u Space; neither is measured on a real JIS
  board.
