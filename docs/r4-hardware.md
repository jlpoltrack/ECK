[ECK docs](overview.md)

# Realforce R4 hardware (wireless, not ported)

What is known about the Topre Realforce R4 for a possible ECK port. Read on 2026-12-18 from Topre's stock image `R4H_verA011.rfb` (disassembly only; no R4 on the bench) and from public teardown photos. ECK does not run on it. Facts are confirmed in code unless marked *inferred*.

## Summary for a port

- **STM32 side: no blocker seen.** The update file uses the same container as ECK's `.hfb` and `.rfb`, with no signature, so an ECK `.rfb` should install through Topre's updater (*inferred*: the updater itself isn't in the file).
- **nRF52 side: no update path in the STM32 image.** The STM32 never sends the nRF52 a firmware image, and the update file carries none. Replacing the nRF52 firmware would need SWD with the case open, through the unpopulated CN1 header (below; lock state unknown). The practical route is to keep Topre's nRF52 firmware and speak its SPI protocol (below). Bluetooth would then carry what that firmware offers: a 6-key boot keyboard report, consumer and mouse reports, pairing and slot commands, and a 64-byte vendor tunnel.
- **New work:** an STM32L4 platform layer (clocks, GPIO, ADC, USB) and settings in flash pages, because the L4 has no data EEPROM.

## MCU, radio and memory

| | |
| --- | --- |
| MCU | STM32L433RCT6P (LQFP64; Cortex-M4F, 256 KB flash in 2 KB pages, 64 KB SRAM) |
| Radio | KAGA FEI EC2832 module (nRF52832; FCC ID 2A6NFEC2832, a re-filing of Taiyo Yuden's RYYEYSHCN) |
| Proximity sensor | I2C1, 7-bit address `0x44` (part unknown; below) |
| Clock | MSI 4 MHz → PLL (M 1, N 40, R 2) → 80 MHz on USB and battery; voltage range 1, 4 flash wait states; APB1 20 MHz, APB2 5 MHz; HSI48 on only with USB power |

Flash map:

| Range | Contents |
| --- | --- |
| `0x08000000-0x0800FFFF` | Topre's bootloader and updater (not in the `.rfb`; vendor command D3 sub-command `0xA1` returns its CRC) |
| `0x08010000-0x0802FFFF` | Application (128 KB; code and constants end at `0x08029ECC`) |
| `0x08030000` | Model record: `R4H` + variant letter, written as `0xA0` bytes |
| `0x08030800` | Log of 32-byte records, 64 per page (valid record: byte 30 = `0x03`, byte 31 a checksum). Byte 2 is the updater flag; bytes 0-1 a u16 the app reports (perhaps the image CRC, as the R3S's Bank 2 tag) |
| `0x08031000` | Second log of the same kind: a 5-entry most-recent list (*inferred*: the order of the connection slots) |
| `0x08032000`, `0x08039000` | A/B settings banks, 14 pages each: `0x6FFE` bytes of state + CRC-16/MCRF4XX, a sequence byte at offset `0x6F7D` picks the newer |

An ECK port should keep `0x08030000-0x08031FFF` (model record and updater flag) and could use the settings banks.

## Update file and updater

`R4H_verA011.rfb` is 131,104 bytes: a 4-byte header, the 128 KB image linked at `0x08010000`, and a 28-byte trailer.

- **Header:** two CRC-16/MCRF4XX values, as in ECK's `.hfb` (`tools/make_hfb.py`). Bytes 2-3 (LE) are the CRC of the image; bytes 0-1 the CRC of everything from byte 2 to the end of the file.
- **Trailer:** `FMT2`, 8 × `0xFF`, model ID `R4H#####`, version bytes `0a 00 01 01` (A011), 4 × `0xFF`. Where the R3S trailer has 12 × `0xFF`, this one starts with `FMT2`.
- **Vendor protocol** (USB interface 2, or Bluetooth through the tunnel below): requests `AA AA <cmd>`, replies `55 55 <cmd>`, as on the R3S. Command 02 returns the model string from `0x08030000` and the version bytes. Command E0 appends a log record with the updater flag set to 1, then resets 500 ms later. At start the app clears the flag when it reads 2 (*inferred*: the bootloader stays in update mode on 1 and writes 2 after flashing). The app has no jump to ST's ROM loader and uses no backup-register magic.
- Other commands: 01 (save), A0-A5 (LED and test modes; A0 sends key reports to the vendor endpoint), D0-D5 (factory: raw key data, counters, sensor registers, nRF52 version, battery, CRCs of both flash areas).

## Pins

From `MX_GPIO_Init` (`0x0801B194`) and the peripheral set-up functions.

| Pins | Role |
| --- | --- |
| PA6, PA7, PA4, PA5, PA0, PA1, PA3, PA2 | Drive lines 0-7 (table `0x08028FFC`); idle high, selected line low |
| PB10, PB2, PB1 | Mux address bits 0, 1, 2 (table `0x0802900C`) |
| PB11 | Mux bank: high for key index < 64, low otherwise |
| PB0 | Held low during each read (*inferred*: mux enable or discharge) |
| PC4 (ADC1 IN13) | Key sense input |
| PH0 | Sense circuit power, off before sleep (*inferred*) |
| PC0 (ADC1 IN1) | Battery voltage |
| PB13, PB14, PB15 (AF5) | SPI2 SCK, MISO, MOSI to the nRF52 |
| PB12 | nRF52 chip select, active low |
| PC6 | nRF52 ready, waited high before each transfer |
| PC7 | nRF52 attention, EXTI falling edge: the 1 ms task reads status (command 04) while it is low |
| PC8 | Set high at start (*inferred*: nRF52 power or enable) |
| PC9 | Pulsed at start only, 10 ms (*inferred*: nRF52 reset) |
| PA15 | USB power present when low (EXTI; *inferred*) |
| PA11, PA12 | USB FS (*assumed*) |
| PB8, PB9 (AF4, open drain) | I2C1 SCL, SDA; timing `0x00100822` (~400 kHz) |
| PB5 | Sensor ready: waited low before transfers; a 2 ms low pulse wakes it |
| PB6 | Sensor output, active low; wakes the keyboard from Stop 2 (*inferred*) |
| PC10 | LED common or enable |
| PC1, PC2, PC3, PC13, PC14, PC15 | Indicator LEDs (vendor command A5 maps one bit to each, with PC10) |
| PB7 | Set from the LED-mode setting on each connection change (*inferred*: brightness or a power indicator) |
| PH1 | High at start, toggled around sleep entry; role unknown |
| PC11, PC12 | Inputs without pulls, never read (straps or spare) |

No pin reads like a power switch: power state comes from PA15 and sleep from the sensor.

## Board (teardown photo of a `39-R4HA-1121` board)

- **CN1, nRF52 SWD:** an unpopulated 4-pin fine-pitch footprint (likely 1 mm JST-SH) beside the KAGA module, wired to test pads `VCC1`, `GND1`, `CLK1`, `DIO1`. With no nRF52 update path in the STM32 firmware, this is presumably how the nRF52 is programmed at the factory.
- **CN2:** an unpopulated 5-pin footprint near the STM32. *Inferred*: STM32 SWD, like the R3S's five pads; not traced.
- **SW1:** a slide switch at the board edge beside the USB-C connector (CN3). No GPIO reads it, so it probably switches the battery in hardware (*inferred*).

## Key matrix and scan

2 mux banks × 8 channels × 8 drive lines = 128 positions, the same scheme as the R3S with different pins. Per key (`0x0801A480`, interrupts off): set bank and mux address; PB0 low and 3 `nop`s; drive line low; one 12-bit ADC conversion (2.5-cycle sampling, ADC clocked from SYSCLK) with no settle delay; drive lines and PB0 high. The ADC is recalibrated whenever it switches between the key and battery channels.

TIM7 ticks at 8 kHz and each tick reads 4 positions, so a full pass takes 32 ticks: 4 ms, ~250 Hz (*inferred*, not measured). On a press candidate a busy-wait of ~1 ms precedes a re-read. A raw reading of 199 or less means "no switch". Default thresholds: press 1500, release 1400. On battery while idle the sense power and TIM7 stop and TIM6 scans at 50 Hz. Deep sleep is Stop 2, woken by the sensor (PB6), USB power (PA15) or the nRF52.

Variants, chosen by the fourth character of the model record (invalid record: C, rewritten):

| Variant | Layout | USB PID | Slot table |
| --- | --- | --- | --- |
| `R4HA` | JIS full size | `0x031E` | `0x08029924` |
| `R4HB` | US full size | `0x031F` | `0x080299A4` |
| `R4HC` | JIS TKL | `0x0320` | `0x08029A24` |
| `R4HD` | US TKL | `0x0321` | `0x08029AA4` |

Base and Fn keymaps (128 u16 HID codes each; `0x10xx` functions, `0xC0xx` consumer codes) sit at `0x0802901C-0x0802971C`.

## STM32 to nRF52 protocol

The STM32 is SPI2 master (mode 3, 8-bit, MSB first, APB1/128 ≈ 156 kHz, no CRC), the same direction as ECK's Hybrid and the reverse of PFU's.

- **Write** (`0x08010A34`): wait for PC6 high, CS low, command byte, payload, CS high.
- **Read** (`0x08010968`): wait for PC6, CS low, command byte, CS high; short delay; wait for PC6, CS low, clock `0xFF` while reading the reply, CS high.

| Write | Payload | Meaning (from callers, *inferred*) |
| --- | --- | --- |
| B0 | 36 bytes | Device name (32 bytes), VID and PID (BE); at start |
| B1 | slot | Pair a new host on slot 0-3 |
| B2 | slot | Reconnect to slot 0-3 |
| B3 | 1 byte | Unknown |
| B4 | `01` | Disconnect (switching to USB, before sleep) |
| B5 | 2 bytes | Before sleep; likely a timeout |
| C0 | 8 bytes | Boot keyboard report |
| C1 | 5 bytes | Consumer report |
| C2 | 8 bytes | Mouse report |
| C3 | 1 byte | Battery level |
| C4 | 64 bytes | Vendor reply to the Bluetooth host |

| Read | Length | Meaning |
| --- | --- | --- |
| 02 | 1 | Ready status at start; retried until not `00`/`FF` |
| 04 | 2 | Status: bit 0 host LEDs changed (then read 05), bit 1 reconnect needed, bit 3 connected, bit 6 vendor request waiting (then read 0A), bit 7 busy |
| 05 | 1 | Host LED state |
| 06-09 | 1 each | nRF52 firmware version |
| 0A | 64 | Vendor request from the Bluetooth host, handled like a USB one |

Over Bluetooth the keyboard sends only the 6-key boot report; NKRO is USB only. Whether the vendor tunnel could carry VIA depends on the nRF52's report map (unknown).

## Proximity sensor

One I2C device at `0x44`: 16-bit registers written as `[reg, lo, hi]`, an ID check (register `0xFE` reads `0xEE`), a 10-byte data block at `0x10`, configuration from `0x0802981C`, and a single `0xFF` write ending each session, with ready (PB5) and output (PB6) lines. That pattern looks like an Azoteq IQS capacitive sensor (*inferred*; read the chip marking to confirm).

## USB and battery

VID `0x0853`, PID per variant, manufacturer `Topre`, product `REALFORCE R4H`, serial from the chip ID. Four interfaces: boot keyboard (EP `0x81`), NKRO plus consumer (EP `0x82`, 32 bytes), vendor `0xFF00` (64 bytes, EP `0x83`/`0x04`), boot mouse (EP `0x85`). Battery: ADC IN1, percent = (raw − 1861) × 100 / 931 + 1, clamped to 1-100.

## Open questions

Each needs an R4.

1. **Updater:** whether it checks only the CRCs and model ID, and what flag value 2 and the record's u16 mean. Dump `0x08000000-0x0800FFFF` through a temporary image installed with the updater, as on the R3S, or over SWD if readout protection allows.
2. **Recovery:** whether ST's ROM USB DFU on the L433 is reachable from an ECK image (AN2606).
3. **nRF52:** whether it is readable (APPROTECT), and its GATT report map: decides VIA over Bluetooth and whether a backup can precede SWD flashing.
4. **Pin roles** of PC8, PC9, PH1, PB0, PB7, PC11, PC12; the sensor's part number; the meaning of B3, B5 and C3: meter, logic analyser on PB12-PB15 and PC6/PC7 during pairing, slot switching and sleep.
5. **Scan timing:** stock samples with no settle delay; measure before choosing ECK's.
