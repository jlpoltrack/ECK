#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

/* Topre Realforce R3 Hybrid US TKL (R3HD11): matrix, layout and EEPROM map.
 * Hardware analysis from stock R3HD_verA017.rfb: docs/r3h-hardware.md. */

#define KEYBOARD_NAME "ECK Realforce R3H"
#define USB_PRODUCT_ID 0x4013             /* distinct from HHKB 0x4010, R3S 0x4011, JIS 0x4012 */

/* --- Matrix Geometry: 16 mux channels (columns) x 6 of the 8 drive lines (rows) --- */
#define MATRIX_ROWS 6
#define MATRIX_COLS 16
// Keep numeric for the VIA JSON generator, which reads these defines directly.
#define NUM_ROWS 6
#define NUM_COLS 16
#define NUM_KEYS 87
#if MATRIX_ROWS != NUM_ROWS || MATRIX_COLS != NUM_COLS
#error "matrix dimensions must match VIA dimensions"
#endif

// {ROW, COL} of each key in physical ANSI TKL order (stock layout table 0x0801E0FC + keymap 0x0801EC14)
// clang-format off
#define LAYOUT { \
    {2, 5},  {2, 6},  {2, 4},  {2, 1},  {2, 2},  {2, 0},  {2, 3},  {2, 15}, {2, 13}, {2, 12}, {2, 14}, {1, 10}, {2, 8},  {2, 10}, {3, 10}, {0, 11}, \
    {3, 5},  {3, 7},  {3, 6},  {3, 4},  {3, 1},  {3, 2},  {3, 0},  {3, 3},  {3, 15}, {3, 13}, {3, 12}, {3, 14}, {3, 9},  {3, 8},  {0, 8},  {1, 8},  {1, 11}, \
    {0, 5},  {0, 7},  {0, 6},  {0, 4},  {0, 1},  {0, 2},  {0, 0},  {0, 3},  {0, 15}, {0, 13}, {0, 12}, {0, 14}, {4, 10}, {5, 8},  {4, 8},  {5, 11}, {4, 11}, \
    {1, 5},  {1, 7},  {1, 6},  {1, 4},  {1, 1},  {1, 2},  {1, 0},  {1, 3},  {1, 15}, {1, 13}, {1, 12}, {1, 14}, {5, 14}, \
    {4, 5},  {4, 7},  {4, 4},  {4, 1},  {4, 2},  {4, 0},  {4, 3},  {5, 3},  {4, 15}, {4, 13}, {4, 12}, {0, 10}, {2, 11}, \
    {5, 5},  {5, 7},  {5, 6},  {5, 0},  {5, 13}, {5, 12}, {0, 9},  {4, 9},  {1, 9},  {2, 9},  {5, 9} \
}
#define LAYOUT_DEFAULT LAYOUT
// clang-format on

/* Measure each key's rest level at start-up (verified on R3HD11: rest 577..888, swing 2035..2353). */
#define BOARD_BOOT_REST 1
#define BOARD_BOOT_REST_MAX 1400   /* higher at start-up: key held, keep the default */
#define BOARD_DEFAULT_REST 750
#define BOARD_TYPICAL_TRAVEL 2100U /* conservative default until per-key calibration is run */
#define BOARD_SCAN_RATE 2          /* 250 Hz while 14/2/9 us stock timing (~2.6 ms) is bench-tuned */
#define BOARD_HOST_LEDS 1          /* Num, Caps and Scroll Lock indicators */
#define BOARD_NOTIFY_LED 1         /* Mode LED (LED 1): confirmation blinks */
#define BOARD_NOTIFY_SOLO 1        /* ...alone and in its own colour (board_leds_notify) */
#define ROM_DFU_KEEP_IOP (1U << 1) /* GPIOB (IOPRSTR/IOPENR bit 1): the DFU LED stays lit */
/* Recovery keys held while plugging in start ST's DFU loader (r3h_matrix.c): Esc {col=5, row=2}
 * and Caps Lock {col=5, row=1}. Also checks physical power button PA10 held at boot if wired. */
#define BOARD_RECOVERY_KEYS {{5, 2}, {5, 1}}
#define BOARD_RECOVERY_MIN 2000
#define BOARD_LED_SETTINGS 1       /* indicator colour and brightness in VIA (IDs 34, 35) */
#define BOARD_LED_COLOUR_DEFAULT 1 /* red (bit 0 red, 1 green, 2 blue) */
#define BOARD_LED_LEVEL_DEFAULT 4  /* 20 %: each LED lit 5 % per level, 25 % at most */

/* --- EEPROM map (data EEPROM 0x08080000-0x080817FF) ---
 * Verified from real R3HD11 stock EEPROM dump: Topre occupies 0x000-0x47F, 0x500-0xBFF,
 * and 0x17C0-0x17FF (Bank 2 CRC-16 tag at 0x17E0 high halfword). The contiguous 3008-byte
 * zero region 0x0C00-0x17BF holds all three ECK records without touching any stock data. */
#define DYNAMIC_KEYMAP_MACRO_BUFFER_SIZE 384U     /* 2 slots x 1096 B = 2192 B <= 2272 B */
#define EEPROM_SETTINGS_ADDR         0x08080C00UL /* ECK settings & calibration (408 B: 0x0C00..0x0D97) */
#define EEPROM_SETTINGS_SIZE         408          /* fixed size per board */
#define EEPROM_VIAL_ADDR             0x08080DA0UL /* Vial dynamic entries (312 B: 0x0DA0..0x0ED7) */
#define EEPROM_VIAL_END              0x08080EE0UL /* 320 B reserved */
#define EEPROM_KEYMAP_SLOTS_ADDR     0x08080EE0UL /* two VIA keymap + macro slots (2192 B: 0x0EE0..0x176F) */
#define EEPROM_KEYMAP_SLOTS_SIZE     0x8E0U       /* 2272 B, ends at 0x17BF below stock 0x17C0 */
#define EEPROM_TOPRE_TAG_ADDR        0x080817E0UL /* Topre's Bank 2 tag */

#define BOARD_VIAL_UID {0x45, 0x43, 0x4B, 0x52, 0x33, 0x48, 0x00, 0x01} /* Vial keyboard ID: "ECKR3H" 1 */

#endif // BOARD_CONFIG_H
