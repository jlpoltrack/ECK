[ECK docs](overview.md)

# VIA

ECK speaks the [VIA](https://www.usevia.app/) protocol (v3: keymap, macros, custom menus) and [Vial](vial.md). The **HHKB Settings** menu works only in the VIA web app, and only in VIA mode: press **Fn + Ctrl + V** first, then connect ([why](vial.md#via-mode)).

**Over Bluetooth (Hybrid):** VIA and Vial work over Bluetooth too: the keyboard shows up as a second device with the Bluetooth name (`HHKB-Hybrid_1`..`4`). Requests take tens of milliseconds, more for the first after a pause ([timings](bench.md#checks-without-keypresses)), so Vial's matrix tester lags a little. Tested on a Mac with vial.rocks and usevia.app (2026-11-26). VIA's update commands and the bootloader jump need USB (over Bluetooth they get VIA's "unhandled" reply); firmware updates over Bluetooth use their own service ([Hybrid updates](hybrid-update.md#2-updating-eck)). A host paired before v0.8.0 doesn't see the VIA service: forget the keyboard and pair again. Only hosts paired with the passkey get VIA over Bluetooth; one request at a time (a second sent before the first is answered replaces it). The Vial desktop app doesn't list it ([why](vial.md#differences-from-vial-qmk-and-side-effects)). How it works: [Hybrid port](hybrid-port.md#bluetooth).

## Load the definition

1. Open the [VIA web app](https://www.usevia.app/), go to **Settings** and enable **Show Design tab**.
2. In **Design**, choose **Load Draft Definition** and select `stm32/via/via.json` (the same file for all three ANSI HHKBs; the JIS HHKBs use `stm32/via/via_jis.json` and the Realforce R3S `stm32/boards/r3s/via.json`, generated from it by `tools/make_jis_via_json.py` and `tools/r3s/make_via_json.py`).
3. Press Fn + Ctrl + V (VIA mode: two blinks; one blink means it went back to Vial), connect the keyboard and open **HHKB Settings** (on the R3S: **Settings**).

If Layer 0 shows blank keys, click Layer 1 and back (a VIA rendering race).

**Linux:** if Chromium sees the keyboard (`cafe:4010`, `4011` R3S, `4012` JIS; a test ID) but VIA says it isn't responding, give the session access to its hidraw devices (USB and Bluetooth; this also lets the `tools/` VIA commands run without `sudo`), then replug, reload VIA and authorize the device:

```bash
sudo tee /etc/udev/rules.d/70-hhkb-via.rules >/dev/null <<'EOF'
SUBSYSTEM=="hidraw", KERNELS=="*:CAFE:401[012].*", TAG+="uaccess"
EOF
sudo udevadm control --reload-rules
```

If it still fails, check `chrome://device-log` for `HID` or `hidraw` entries.

## Settings

A keyboard with no saved settings uses PFU's factory thresholds with custom calibration and Rapid Trigger off.

- **Tapping term:** 50–500 ms (default 220). **Quick tap:** 0–500 ms (default 150; 0 disables). **Permissive hold** (default on): a tap-hold key holds when another key goes down.
- **Actuation, hysteresis, Rapid Trigger press/release sensitivity:** 0.1–4.0 mm. **RT top dead zone:** 0.0–0.6 mm. Defaults: actuation 3.0 mm, hysteresis 0.4 mm. Millimetres map the calibrated signal range onto a nominal 4 mm travel; they are a scale, not a measurement (the sensor response is non-linear).
- **Chord key** (HHKB): **Ctrl** (default, as PFU) or **Alt**, the key held with Fn for every chord (Mac/Win, VIA mode, Bluetooth), by position: the left Alt, or the left ◇ when SW5 swaps them (on the ANSI board not with SW4, which makes that ◇ Fn). With Alt, hold Fn first: Alt then waits for the next key, so a chord sends no Alt (Windows opens the menu bar on a lone Alt) and any other key gets Alt first. While Fn is held, that key does nothing alone (a Fn-layer mapping there is lost) and Ctrl is an ordinary key.
- **LEDs PA8 and PA9:** Off, Debug heartbeat, Caps Lock, Fn layer, System 2, or Bluetooth status (Hybrid). Defaults: Caps Lock and Fn layer (Classic); Bluetooth status and Off (Hybrid).
- **R3S indicators:** colour (red, green, yellow, blue, magenta, cyan, white) and brightness (5-25 %) for all four, default red at 20 %; the Simple Mode LED takes the LED modes above.

Scan rates are fixed, not settings: 1000 Hz over USB (JIS and R3S 500 Hz: their scans take over 1 ms), 250 Hz over Bluetooth, 50 Hz while the computer sleeps.

**Firmware** shows the version and, on the Hybrid, the Bluetooth connection timing the host granted (interval, latency, timeout; ECK asks for 7.5-15 ms, a Mac picks 15 ms).

**Reset:** turn on **Allow settings reset**, then click **Reset all settings**: every setting above returns to its default (chord key Ctrl), and custom calibration and System 2 are cleared; the keymap, macros, Vial entries, Bluetooth pairings and USB/Bluetooth choice stay. The keyboard restarts. The toggle is off again after any restart. It does nothing if the settings area holds data that isn't ECK's.

**Systems:** assign **System 1** (`0x7E00`) or **System 2** (`0x7E01`) to switch between layers 0/1 and 2/3. Put each selector where the other system can reach it.

**TO and DF** (Layers tab; `0x5200` + layer, `0x5240` + layer) act on press, as in QMK. **TO(n)** turns on layer n and turns off every other persistent layer except the base: the default layer, and layer 2 in System 2. Layers a key holds (`MO`, Layer-Tap, one-shot layer) stay on until it is released ([shared holds](#shared-holds)), where QMK's TO turns them off. **DF(n)** makes layer n the default layer, in place of layer 0 (or the last DF layer): always on, under every other layer, so `TG` or Layer Down on it does nothing. A layer held during DF stays momentary. DF lasts until restart, as QMK's DF; System 1 and 2 then switch layer 2 over the DF layer. Point DF only at a full layer: layer 0 is then off, so a transparent key on the DF layer does nothing (DF(1) on the stock Fn layer leaves no letters, and no way back but a restart unless that layer has a DF(0) key). A key for a layer the keymap lacks does nothing.

## Shared holds

A key, modifier or momentary layer stays down until the last key holding it is released. Two keys on `MO(1)`, or Left Shift held while a Mod-Tap Shift or a one-shot Shift ends, keep the layer or Shift, and a keycode on two keys stays down until both are up. Layers have two parts: momentary holds (`MO`, Layer-Tap held, one-shot layer) and persistent layers (`TG`, `TO`, `DF`, Layer Lock, Layer Up/Down, the System keys). A layer is on while it has either, so releasing an `MO` never undoes a `TG`, and toggling off a held layer leaves it on until its key is released. Layer Up turns on the layer above the active one; Layer Down turns the active layer off, unless a key still holds it or it is the default layer. A macro's Down holds its key until a macro's Up of that key (in the same or another macro); the Up releases nothing a macro didn't press, and repeated Downs hold the key once. A macro started while another is still playing releases the keys the first one's Downs hold, since its Ups won't run. Each count stops at 255.

## Calibration

1. Release all keys.
2. Click **Start calibration** (records rest levels).
3. Fully press every key you want calibrated. To see which are done, open VIA's **Key Tester** with **Test Matrix** on; calibration keeps running across tabs.
4. Click **Finish and save** (only keys with a valid range are updated; this also turns on **Use custom calibration**).

From **Start calibration** until **Finish and save** the keyboard types nothing: presses show only in the Key Tester. Calibration needs USB (not Bluetooth): it is cancelled, keeping the previous one, if USB disconnects, after 10 minutes, or at a restart. Outside calibration a key's range never changes, so recalibrate after changing domes, rings or travel, and after updating to v0.10.3 from an older version if you use custom calibration (its shorter scan reads a full press ~2-5 % short of the stored one, so a 3.8-4.0 mm actuation point may not be reached; recalibrating also restores keys whose rest level an older version replaced).

The status counter doesn't update by itself: click **Refresh status**. For live progress, turn on **Calibration Monitor (HID Console)** in the same section and watch the [HID Console](debug.md).

## Storage

Settings and calibration are at EEPROM `0x08081500`. The keymap (16-bit VIA keycodes) and macros (512 bytes for all 16) share two alternating, checksummed slots at `0x08080600`, saved about 0.5 s after the last edit. Slots from earlier firmware are read and converted. `KC_NO` blocks a key; `KC_TRNS` falls through to the layer below. Full EEPROM map: [Hybrid hardware](hybrid-hardware.md#memory-map).
