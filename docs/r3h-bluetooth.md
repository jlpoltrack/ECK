[ECK docs](overview.md)

# Realforce R3 Hybrid: Bluetooth side

What a Bluetooth port of ECK to the R3 Hybrid US TKL (`R3HD11`, [PR #18](https://github.com/jlpoltrack/ECK/pull/18)) can rely on. Read on 2026-12-29 from Topre's `R3HD_verA015.rfb` and `R3HD_verA017.rfb` (disassembly, and emulation of the nRF52 pin set-up; no R3H on the bench). Confirmed in code unless marked *inferred*. Addresses `0x2xxxx` are the nRF52 app (identical in both files), `0x0801xxxx` the A0.15 STM32 app.

## Verdict

ECK's own nRF52 firmware should fit with small changes: link pins, SPI direction, app address, clock crystal, DC/DC setting and update staging all match the HHKB Hybrid. The STM32 side needs new pins, power, battery and sleep code. Two things need a keyboard: that Topre's nRF52 bootloader installs an ECK image, and a recovery-mode line.

## Link

| Signal | STM32 | nRF52 | HHKB Hybrid |
| --- | --- | --- | --- |
| SCK / MOSI / MISO | PB3 / PB5 / PB4 | P0.25 / P0.23 / P0.24 (`0x2893a`) | same |
| CS | PA15 | P0.22 | same |
| Reset | PC10: high 10 ms, then low (`0x08015f6e`) | reset pin (*inferred*) | PD2, same polarity |
| Ready, high = may transfer | PC12 | P0.17 (*inferred* from use) | none |
| Attention, low = status changed | PB7 | P0.14 (*inferred* from use) | none |
| Recovery request | none found | P0.18: input without pull, wakes on low, empty handler | PB6 |

- The nRF52 is SPI slave (SPIS0, mode 3), as in ECK and unlike PFU's app. ECK uses mode 0 on both chips, which it can keep.
- PC11 is in the pin table (`0x0801d8f8`), but neither version configures or uses it.
- P0.26 and P0.27 are inputs with pull-ups, never read.

## nRF52 set-up

| Item | Topre R3H | ECK |
| --- | --- | --- |
| SoftDevice | S132, firmware ID `0x00A8` (v6.0.0) | v7.2.0, app also at `0x26000` |
| LF clock | crystal, 20 ppm (`0x315ea`) | crystal, 100 ppm |
| DC/DC | on (`0x2872e`) | on |
| Staged image / record | `0x37000` / `0x36000` (`0x2a864`, `0x2a8cc`) | same |
| Record | size, 0, MD5, CRC-16/MODBUS of the first 24 bytes | same |

The bootloader isn't in the update files. That it matches PFU's is *inferred* from the identical staging format.

## Topre's link protocol

The [R4's commands](r4-hardware.md#stm32-to-nrf52-protocol): B0-B4, C0 (8-byte boot keyboard report), C1, C3, and reads 02-09. Updates use D0 (start), D1 (length, sequence, up to 48 bytes) and D2 (MD5). Each write is checked by reading register 03 back. An STM32 app that spoke this could use Topre's nRF52 firmware unchanged, but with 6-key reports and no VIA or updates over Bluetooth.

## Port notes

- **Recovery mode needs another trigger.** ECK's nRF52 app enters it when P0.18 is high at start, and no STM32 line to P0.18 is known. Holding CS low during reset would use a wire known to exist.
- **Never leave Topre's STM32 app with ECK's nRF52 app:** it waits without a timeout for the ready line (`0x08015f66`), which ECK doesn't drive. Going back to stock is nRF52 first, as on the HHKB.
- STM32 differences from the HHKB: power button PA10, USB detect PB8, battery voltage on ADC PC3 (not three detectors), other matrix, supply and LED pins.
- The boot stub needs the R3H's pins and boot tag (EEPROM `0x17E2`).

## To check on a keyboard

1. Bank 1, EEPROM and option bytes backed up over DFU, before anything else.
2. An ECK nRF52 image installs, and recovery mode can replace it.
3. Typing, pairing and slots; sleep, wake and battery current.
4. 500 Hz scan on USB (rest noise and missed scans).
