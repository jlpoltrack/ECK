#ifndef BOARD_H
#define BOARD_H

/* Realforce R3 Hybrid US TKL (R3HD11) indicators for indicators_system.c. */
#include <stdbool.h>
#include <stdint.h>

/* Num, Caps and Scroll Lock follow the host; Mode LED shows VIA LED 1 (default: Fn layer). */
void board_leds_init(void);
void board_leds_off(void);
void board_leds_write(bool lit0, bool lit1, uint8_t host_leds);
/* A confirmation blink (BOARD_NOTIFY_SOLO): Mode LED alone, blue. */
void board_leds_notify(bool on);
/* Before ST's DFU loader: Mode LED stays lit magenta through the update. */
void board_leds_dfu(void);
/* The recovery keys were held at start-up (BOARD_RECOVERY_KEYS): start ST's DFU loader. */
bool board_recovery_requested(void);

#endif
