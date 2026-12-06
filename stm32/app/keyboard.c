// FreeRTOS includes
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"

// Standard C includes
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// Core modules
#include "hold_tap.h"
#include "events.h"
#include "keyboard.h"
#include "layers.h"
#include "macros.h"
#include "oneshot.h"

// Project includes
#include "config.h"
#include "ec_settings.h"
#include "keys.h"
#include "platform.h"
#include "matrix.h"
#include "task_internal.h"
#include "usb.h"

#include "via.h"
#ifdef VIAL_ENABLE
#include "vial.h"
#endif

/**
 * @brief Enter bootloader mode for firmware update via platform abstraction.
 */
void bootloader_jump(void) {
    platform_bootloader_jump();
}

// FreeRTOS queues
extern QueueHandle_t matrix_queue;

// Keep the key resolved at press time for every matrix position. A layer can
// change while any number of keys are held, so releases must use that value.
static uint32_t s_active_keys[NUM_ROWS][NUM_COLS];

void keyboard_record_pressed_key(uint8_t row, uint8_t col, uint32_t key) {
    if (row < NUM_ROWS && col < NUM_COLS) {
        s_active_keys[row][col] = key;
    }
}

static uint32_t pop_pressed_key(uint8_t row, uint8_t col) {
    if (row < NUM_ROWS && col < NUM_COLS && s_active_keys[row][col] != 0) {
        uint32_t key = s_active_keys[row][col];
        s_active_keys[row][col] = 0;
        return key;
    }
    return layers_lookup_key(row, col);
}

/**
 * @brief Apply one key event to the HID report and send it (USB task queue or Bluetooth).
 * @param keycode 16-bit USB HID / Consumer keycode.
 * @param pressed True for keydown, false for keyup.
 */
void keyboard_send_key(uint16_t keycode, bool pressed) {
    usb_process_key(keycode, pressed);
}

/**
 * @brief Send modifier keys (Ctrl, Shift, Alt, GUI).
 * @param mod_mask Bitmask (MOD_LCTRL, etc.); 0xE0..0xE7 are masks here too (e.g. RShift+RAlt+RGUI).
 * @param pressed True for keydown, false for keyup.
 */
void keyboard_send_modifiers(uint8_t mod_mask, bool pressed) {
    usb_process_modifiers(mod_mask, pressed);
}

/**
 * @brief Initialize all keyboard submodules (layers, hold-tap, one-shot, VIA keymap).
 */

void keyboard_init(void) {
    layers_init();
    hold_tap_init();
    oneshot_init();
    memset(s_active_keys, 0, sizeof(s_active_keys));

    via_init();
    keyboard_platform_init();
}

// Layer 2 in System 2: part of the base, with the default layer (indicators_system.c sets it)
static uint16_t system_layer(void) {
    return eck_get_system() ? (uint16_t)(1U << 2) : 0U;
}

static bool process_system_key(uint32_t key, bool pressed) {
    if (key == K_LYRUP || key == K_LYRDWN) {
        if (pressed) layers_step(key == K_LYRUP); // persistent: no hold left for a release to end
        return true;
    }
    if (key == K_BOOTLOADER) {
        if (pressed) {
            bootloader_jump();
        }
        return true;
    }
    return false;
}

/**
 * @brief Process decoded 32-bit keycode actions (Macros, Layer Switch, One-Shot, Hold-Tap, Standard HID).
 * @param row Matrix row index.
 * @param col Matrix column index.
 * @param key 32-bit composite keycode.
 * @param pressed True for press, false for release.
 * @param batched True for keys from a scan snapshot: plain HID keys share one report per scan.
 */
static void process_matrix_action(uint8_t row, uint8_t col, uint32_t key, bool pressed, bool batched) {
    if (!batched || key >= 0xe0) usb_flush_batched_keys();
    if (key == 0 || key == K_NULL)
        return;

    // 0. Board keycodes (Bluetooth passkey, system select): events.c
    if (events_process_key(key, pressed)) {
        return;
    }

    // 1. Process dynamic/static macro playback
    if (macros_process_key(key, pressed)) {
        return;
    }

#ifdef VIAL_ENABLE
    // 1b. Vial: tap dance, repeat keys, Caps Word, Layer Lock, key overrides
    if (vial_features_process(row, col, key, pressed)) {
        return;
    }
#endif

    // 2. Layer Momentary Activation (unified L_0..L_15 and MO(layer))
    if ((key >= L_0 && key <= L_15) || ((key & 0xFF000000) == KIND_MO)) {
        uint8_t lyr = (key >= L_0 && key <= L_15) ? (uint8_t)(key - L_0) : (uint8_t)(key & 0xFF);
        if (pressed) {
            layers_on(lyr);
        } else {
            layers_off(lyr);
        }
        return;
    }

    // 3. Toggle Layer (TG(layer)) persistent state toggle
    if ((key & 0xFF000000) == KIND_TG) {
        uint8_t lyr = (uint8_t)(key & 0xFF);
        if (pressed) {
            layers_toggle(lyr);
        }
        return;
    }

    // 3b. TO(layer): that layer over the base only; DF(layer): new default layer. On press, as QMK.
    if ((key & 0xFF000000) == KIND_TO || (key & 0xFF000000) == KIND_DF) {
        uint8_t lyr = (uint8_t)(key & 0xFF);
        if (pressed && lyr < layers_get_count()) {
            if ((key & 0xFF000000) == KIND_DF) { // DF swaps out the old default, which may be layer 2
                layers_set_default(lyr);
                layers_set_state((uint16_t)(layers_get_persistent_state() | system_layer()));
            } else { // the base is the default layer, and layer 2 in System 2
                layers_set_state((uint16_t)(layers_get_default() | system_layer() | (1U << lyr)));
            }
        }
        return;
    }

    // 4. Modified Key (e.g. LSFT(KC_A), LCTL(KC_C))
    if ((key & 0xFF000000) == KIND_MK) {
        uint8_t mod_mask = (uint8_t)((key >> 8) & 0xFF);
        uint8_t kc = (uint8_t)(key & 0xFF);
        usb_process_key_with_modifiers(mod_mask, kc, pressed);
        return;
    }

    // 5. One Shot Key (OSM modifiers / OSL layers)
    if (oneshot_process_event(key, pressed)) {
        return;
    }

    // 6. Hold-Tap Dual-Role Key (e.g. LT layer-tap, MT mod-tap)
    if (hold_tap_process_event(row, col, key, pressed)) {
        return;
    }

    // 7. System, Layer Up/Down and Bootloader
    if (process_system_key(key, pressed)) {
        return;
    }

    // 8. Consumer Media Keys
    if ((key & 0xFF000000) == KIND_CONSUMER) {
        uint16_t consumer_usage = (uint16_t)(key & 0xFFFF);
        keyboard_send_key((uint16_t)(consumer_usage | KEY_CONSUMER_FLAG), pressed);
        return;
    }

    // 9. Standard HID Keycode
    if (batched && key < 0xe0) {
        usb_process_batched_key((uint16_t)key, pressed);
        return;
    }
    keyboard_send_key((uint16_t)key, pressed);
}

static void handle_press(uint8_t row, uint8_t col, bool batched) {
    // Permissive Hold: resolve other pending HT keys immediately
    hold_tap_permissive_resolve(row, col);

    // Resolve key from active layer stack
    uint32_t key = layers_lookup_key(row, col);
#ifdef VIAL_ENABLE
    key = vial_features_on_press(row, col, key);
#endif
    // Nothing (K_NULL) when it resolved to nothing: its release must not look the key up again
    keyboard_record_pressed_key(row, col, key ? key : K_NULL);

    // Notify One-Shot subsystem of key press
    oneshot_on_key_press(key);

    // Process action
    process_matrix_action(row, col, key, true, batched);
#ifdef VIAL_ENABLE
    oneshot_after_key_press();
#endif
}

static void handle_release(uint8_t row, uint8_t col, bool batched) {
    uint32_t key = pop_pressed_key(row, col);

    // Process action release
    process_matrix_action(row, col, key, false, batched);

    // Notify One-Shot subsystem of key release
    oneshot_on_key_release();
}

void keyboard_handle_press(uint8_t row, uint8_t col) {
    handle_press(row, col, false);
}

#ifdef VIAL_ENABLE

/* Entries can name each other (a tap dance outputting a key that outputs it again): presses
 * nested deeper than this are dropped, so no setting can overflow the stack. */
#define VIRTUAL_DEPTH_MAX 3
static uint8_t s_virtual_depth;

uint32_t keyboard_virtual_press(uint8_t slot, uint32_t key) {
    if (s_virtual_depth >= VIRTUAL_DEPTH_MAX) return 0;
    s_virtual_depth++;
    hold_tap_permissive_resolve(KEYBOARD_VIRTUAL_ROW, slot);
    key = vial_features_on_press(KEYBOARD_VIRTUAL_ROW, slot, key);
    oneshot_on_key_press(key);
    process_matrix_action(KEYBOARD_VIRTUAL_ROW, slot, key, true, false);
    oneshot_after_key_press();
    s_virtual_depth--;
    return key ? key : K_NULL; // nonzero, so the caller still releases it
}

void keyboard_virtual_release(uint8_t slot, uint32_t key) {
    if (s_virtual_depth >= VIRTUAL_DEPTH_MAX) return;
    s_virtual_depth++;
    process_matrix_action(KEYBOARD_VIRTUAL_ROW, slot, key, false, false);
    oneshot_on_key_release();
    s_virtual_depth--;
}

bool keyboard_process_virtual(uint8_t slot, uint32_t key, bool pressed) {
    if (s_virtual_depth >= VIRTUAL_DEPTH_MAX) return false;
    s_virtual_depth++;
    process_matrix_action(KEYBOARD_VIRTUAL_ROW, slot, key, pressed, false);
    s_virtual_depth--;
    return true;
}
#endif

static BaseType_t receive_matrix_event(matrix_event_t *event, TickType_t wait) {
    static uint16_t rows[NUM_ROWS];
    static uint16_t pending;
    static uint8_t row;
    static uint8_t col;
    static bool first;
    _Static_assert(NUM_COLS <= 16 && NUM_ROWS <= MATRIX_EVENT_ROW_MASK + 1,
                   "matrix row snapshot is limited to 16 columns and 64 rows");

    while (pending == 0) {
        if (xQueueReceive(matrix_queue, event, wait) != pdTRUE) return pdFALSE;
        if (!(event->row & MATRIX_EVENT_ROW_SNAPSHOT)) return pdTRUE;
        row = event->row & MATRIX_EVENT_ROW_MASK;
        if (row >= NUM_ROWS) continue;
        uint16_t state = ((uint16_t)event->row_state_hi << 8) | event->col;
        pending = (state ^ rows[row]) & (UINT32_C(0xffff) >> (16 - NUM_COLS));
        rows[row] = state;
        col = 0;
        first = (event->row & MATRIX_EVENT_SCAN_START) != 0;
    }
    while (!(pending & (1U << col))) ++col;
    uint16_t bit = (uint16_t)(1U << col);
    pending &= (uint16_t)~bit;
    *event = (matrix_event_t){
        .row = row, .col = col, .pressed = (rows[row] & bit) != 0,
        .batched = true, .batch_start = first,
    };
    first = false;
    return pdTRUE;
}

/**
 * @brief Core event processing loop: checks timeouts across all subsystems and dispatches matrix events.
 */
void keyboard_check(void) {
    TickType_t now = xTaskGetTickCount();

    // 1. Process active timeouts and determine earliest wakeup deadline
    TickType_t next_deadline = portMAX_DELAY;
    TickType_t r;
#ifdef VIAL_ENABLE
    // First: what it presses (a flushed mod-tap, a macro) is then seen by the checks below
    if (vial_features_has_active() && (r = vial_features_check_timeouts(now)) < next_deadline)
        next_deadline = r;
#endif
    if (hold_tap_has_active() && (r = hold_tap_check_timeouts(now)) < next_deadline)
        next_deadline = r;
    if (oneshot_has_active() && (r = oneshot_check_timeouts(now)) < next_deadline)
        next_deadline = r;
    if (macros_has_active() && (r = macros_check_timeouts(now)) < next_deadline)
        next_deadline = r;

    keyboard_platform_tick(now);
    if ((r = keyboard_platform_timeout()) < next_deadline) next_deadline = r;

    if (next_deadline < 1)
        next_deadline = 1;

    // 2. Receive and process matrix events
    matrix_event_t matrix_event;
    if (pdTRUE == receive_matrix_event(&matrix_event, next_deadline)) {
        do {
            bool batched = matrix_event.batched;
            if (!batched || matrix_event.batch_start) usb_flush_batched_keys();
            uint8_t row = matrix_event.row;
            uint8_t col = matrix_event.col;
            bool pressed = matrix_event.pressed;

            // Board matrix handlers (events.c); true consumes the event
            if (events_matrix_change(row, col, pressed)) {
                continue;
            }

            if (pressed) {
#ifdef VIAL_ENABLE
                if (vial_combo_on_press(row, col, xTaskGetTickCount())) continue;
#endif
                handle_press(row, col, batched);
            } else {
#ifdef VIAL_ENABLE
                if (vial_combo_on_release(row, col)) continue;
#endif
                handle_release(row, col, batched);
            }
        } while (pdTRUE == receive_matrix_event(&matrix_event, 0));
        usb_flush_batched_keys();
    }
}

/**
 * @brief FreeRTOS task responsible for keyboard logic and state machine.
 */
void keyboard_task(void *pvParameters) {
    (void)pvParameters;
    keyboard_init();
    while (1) {
        keyboard_check();
    }
}
