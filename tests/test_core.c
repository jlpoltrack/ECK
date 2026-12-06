#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>

#define events_map_key hook_map_key

// Include mocks
#include "mocks/FreeRTOS.h"
#include "mocks/queue.h"
#include "mocks/task.h"

// Global mock tick counter
TickType_t g_mock_ticks = 0;

// Test event recording structures
typedef struct {
    uint16_t keycode;
    bool pressed;
} key_event_record_t;

typedef struct {
    uint8_t mod_mask;
    bool pressed;
} mod_event_record_t;

#define MAX_RECORDS 64
static key_event_record_t s_recorded_keys[MAX_RECORDS];
static size_t s_recorded_keys_count = 0;

static mod_event_record_t s_recorded_mods[MAX_RECORDS];
static size_t s_recorded_mods_count = 0;

void mock_reset_records(void) {
    s_recorded_keys_count = 0;
    s_recorded_mods_count = 0;
    g_mock_ticks = 0;
}

void keyboard_send_key(uint16_t keycode, bool pressed) {
    if (s_recorded_keys_count < MAX_RECORDS) {
        s_recorded_keys[s_recorded_keys_count++] = (key_event_record_t){keycode, pressed};
    }
}

void keyboard_send_modifiers(uint8_t mod_mask, bool pressed) {
    if (s_recorded_mods_count < MAX_RECORDS) {
        s_recorded_mods[s_recorded_mods_count++] = (mod_event_record_t){mod_mask, pressed};
    }
}

void oneshot_send_lazy_mods(void) {}
void oneshot_on_tap_key(void) {}
uint32_t hook_map_key(uint8_t row, uint8_t col, uint32_t key) { (void)row; (void)col; return key; }

// --- Test 1: Hold-Tap and Priority Modes ---
#define QUICK_TAP_TERM 150
#include "keys.h"
#include "hold_tap.h"
#include "hold_tap.c"

static void test_hold_tap_tap_before_timeout(void) {
    mock_reset_records();
    hold_tap_init();

    // HT key: Hold = K_LCTL (0xE0), Tap = K_A
    uint32_t ht_key = HT(K_LCTL, K_A);

    // Press key at t=100
    g_mock_ticks = 100;
    bool handled = hold_tap_process_event(0, 0, ht_key, true);
    assert(handled == true);
    assert(hold_tap_has_active() == true);
    assert(s_recorded_keys_count == 0);
    assert(s_recorded_mods_count == 0);

    // Release key at t=150 (elapsed 50ms < 200ms TAPPING_TERM)
    g_mock_ticks = 150;
    handled = hold_tap_process_event(0, 0, ht_key, false);
    assert(handled == true);
    assert(hold_tap_has_active() == false);

    // Verify tap event: K_A pressed and released
    assert(s_recorded_keys_count == 2);
    assert(s_recorded_keys[0].keycode == K_A && s_recorded_keys[0].pressed == true);
    assert(s_recorded_keys[1].keycode == K_A && s_recorded_keys[1].pressed == false);
    assert(s_recorded_mods_count == 0);

    printf("  ✔ test_hold_tap_tap_before_timeout passed\n");
}

static void test_hold_tap_hold_after_timeout(void) {
    mock_reset_records();
    hold_tap_init();

    // Mod-Tap: Hold = K_LCTL (0xE0), Tap = K_A
    uint32_t ht_key = HT(K_LCTL, K_A);

    // Press key at t=100
    g_mock_ticks = 100;
    hold_tap_process_event(0, 0, ht_key, true);

    // Advance time to t=301 (> 200ms)
    g_mock_ticks = 301;
    TickType_t next_deadline = hold_tap_check_timeouts(g_mock_ticks);
    (void)next_deadline;

    // Verify modifier activated (target >= 16 sent to keyboard_send_modifiers)
    assert(s_recorded_mods_count == 1);
    assert(s_recorded_mods[0].mod_mask == MOD_LCTRL && s_recorded_mods[0].pressed == true);
    assert(s_recorded_keys_count == 0);

    // Release key at t=400
    g_mock_ticks = 400;
    hold_tap_process_event(0, 0, ht_key, false);

    // Verify modifier released
    assert(s_recorded_mods_count == 2);
    assert(s_recorded_mods[1].mod_mask == MOD_LCTRL && s_recorded_mods[1].pressed == false);
    assert(s_recorded_keys_count == 0);

    printf("  ✔ test_hold_tap_hold_after_timeout passed\n");
}

static void test_hold_tap_layer_tap(void) {
    mock_reset_records();
    hold_tap_init();
    layers_init();

    // Layer-Tap: Hold = Layer 1 (< 16), Tap = K_B
    uint32_t lt_key = HT(1, K_B);

    // Press key at t=100
    g_mock_ticks = 100;
    hold_tap_process_event(0, 1, lt_key, true);

    // Advance time to t=301 (> 200ms)
    g_mock_ticks = 301;
    hold_tap_check_timeouts(g_mock_ticks);

    // Layer 1 should now be active
    assert(layers_get_active() == 1);

    // Release key at t=400
    g_mock_ticks = 400;
    hold_tap_process_event(0, 1, lt_key, false);

    // Layer 1 should be turned off, returning to Layer 0
    assert(layers_get_active() == 0);

    printf("  ✔ test_hold_tap_layer_tap passed\n");
}

static void test_hold_tap_custom_timeout(void) {
    mock_reset_records();
    hold_tap_init();

    // HT key with individual timeout of 80ms
    uint32_t ht_key = HT_T(K_LSFT, K_B, 80);

    // Press key at t=100
    g_mock_ticks = 100;
    hold_tap_process_event(0, 1, ht_key, true);

    // At t=150 (50ms elapsed): should NOT be hold yet
    g_mock_ticks = 150;
    hold_tap_check_timeouts(g_mock_ticks);
    assert(s_recorded_mods_count == 0);

    // At t=185 (85ms elapsed > 80ms): should be HOLD
    g_mock_ticks = 185;
    hold_tap_check_timeouts(g_mock_ticks);
    assert(s_recorded_mods_count == 1);
    assert(s_recorded_mods[0].mod_mask == MOD_LSHIFT && s_recorded_mods[0].pressed == true);

    // Release at t=200
    g_mock_ticks = 200;
    hold_tap_process_event(0, 1, ht_key, false);
    assert(s_recorded_mods_count == 2);
    assert(s_recorded_mods[1].mod_mask == MOD_LSHIFT && s_recorded_mods[1].pressed == false);

    printf("  ✔ test_hold_tap_custom_timeout passed\n");
}

static void test_hold_tap_mod_mask(void) {
    mock_reset_records();
    hold_tap_init();

    // VIA mod-tap LSFT_T(B): mask 0x02 must hold Shift, not layer 2
    uint32_t mt_key = MT(MOD_LSHIFT, K_B);
    g_mock_ticks = 100;
    hold_tap_process_event(0, 1, mt_key, true);
    g_mock_ticks = 100 + 1000;
    hold_tap_check_timeouts(g_mock_ticks);
    assert(s_recorded_mods_count == 1 && s_recorded_mods[0].mod_mask == MOD_LSHIFT && s_recorded_mods[0].pressed);
    hold_tap_process_event(0, 1, mt_key, false);
    assert(s_recorded_mods_count == 2 && !s_recorded_mods[1].pressed);
    assert(layers_get_active() == 0);

    printf("  ✔ test_hold_tap_mod_mask passed\n");
}

static void test_hold_tap_quick_tap_repeat(void) {
    mock_reset_records();
    hold_tap_init();

    // Mod-Tap: Hold = K_LCTL, Tap = K_A
    uint32_t ht_key = HT(K_LCTL, K_A);

    // 1. Initial quick tap: press at t=100, release at t=150 (50ms duration)
    g_mock_ticks = 100;
    hold_tap_process_event(0, 0, ht_key, true);
    g_mock_ticks = 150;
    hold_tap_process_event(0, 0, ht_key, false);

    // Verify initial tap was sent (K_A press + release)
    assert(s_recorded_keys_count == 2);
    assert(s_recorded_keys[0].keycode == K_A && s_recorded_keys[0].pressed == true);
    assert(s_recorded_keys[1].keycode == K_A && s_recorded_keys[1].pressed == false);
    assert(s_recorded_mods_count == 0);

    // 2. Quick double tap: press again at t=230 (80ms after release <= QUICK_TAP_TERM 150ms)
    g_mock_ticks = 230;
    hold_tap_process_event(0, 0, ht_key, true);

    // Should immediately send K_A pressed (repeat mode, continuous hold)
    assert(s_recorded_keys_count == 3);
    assert(s_recorded_keys[2].keycode == K_A && s_recorded_keys[2].pressed == true);
    assert(s_recorded_mods_count == 0);

    // Advance time past tapping term to t=500: should NOT become a modifier!
    g_mock_ticks = 500;
    hold_tap_check_timeouts(g_mock_ticks);
    assert(s_recorded_mods_count == 0);

    // Release key at t=600: should release K_A
    g_mock_ticks = 600;
    hold_tap_process_event(0, 0, ht_key, false);
    assert(s_recorded_keys_count == 4);
    assert(s_recorded_keys[3].keycode == K_A && s_recorded_keys[3].pressed == false);
    assert(s_recorded_mods_count == 0);

    printf("  ✔ test_hold_tap_quick_tap_repeat passed\n");
}

// --- Test 2: Layers Logic ---
#define DEFINE_KEYMAP
#include "mocks/config.h"

// Define a test keymap with 3 layers
const uint32_t keymap[3][NUM_KEYS] = {
    // Layer 0 (Base): A, B, C, D, E, F
    [0] = { K_A, K_B, K_C, K_D, K_E, K_F },
    // Layer 1: 1, TRNS, 3, TRNS, 5, 6
    [1] = { K_1, K_TRNS, K_3, K_TRNS, K_5, K_6 },
    // Layer 2: TRNS, TRNS, K_X, TRNS, TRNS, TRNS
    [2] = { K_TRNS, K_TRNS, K_X, K_TRNS, K_TRNS, K_TRNS }
};
const size_t keymap_layers = 3;

#define VIAL_ENABLE // Layer Lock is a Vial feature
#include "layers.h"
#include "layers.c"
#undef VIAL_ENABLE

via_storage_t via_storage;

static void test_layers_stack_and_fallthrough(void) {
    memcpy(dynamic_keymap, keymap, sizeof(keymap)); // as via_init() does on the firmware
    layers_init();

    assert(layers_get_active() == 0);
    assert(layers_get_state() == 1); // Bit 0 active

    // Layer 0 lookups
    assert(layers_lookup_key(0, 0) == K_A);
    assert(layers_lookup_key(0, 1) == K_B);
    assert(layers_lookup_key(0, 2) == K_C);

    // Turn on Layer 1
    layers_on(1);
    assert(layers_get_active() == 1);
    assert(layers_lookup_key(0, 0) == K_1); // Overridden by Layer 1
    assert(layers_lookup_key(0, 1) == K_B); // K_TRNS falls through to Layer 0

    // Turn on Layer 2 (higher priority)
    layers_on(2);
    assert(layers_get_active() == 2);
    assert(layers_lookup_key(0, 2) == K_X); // Layer 2 overrides Layer 1 and 0
    assert(layers_lookup_key(0, 0) == K_1); // K_TRNS on L2 falls through to L1 K_1
    assert(layers_lookup_key(0, 1) == K_B); // K_TRNS on L2 and L1 falls through to L0 K_B

    // Turn off Layer 2
    layers_off(2);
    assert(layers_get_active() == 1);
    assert(layers_lookup_key(0, 2) == K_3); // Restores Layer 1

    // K_NULL (VIA KC_NO) blocks the layers below, unlike K_TRNS
    dynamic_keymap[1][1] = K_NULL;
    assert(layers_lookup_key(0, 1) == K_NULL);
    dynamic_keymap[1][1] = K_TRNS;

    // TG only flips the persistent bit: the held layer stays until its key is released
    layers_toggle(1);
    layers_toggle(1);
    assert(layers_get_active() == 1);
    layers_off(1);
    assert(layers_get_active() == 0);
    assert(layers_lookup_key(0, 0) == K_A); // Restores Layer 0

    // Base layer safety: turn off all layers, layer 0 must remain active
    layers_off(0);
    assert(layers_get_active() == 0);
    assert(layers_get_state() == 1);

    printf("  ✔ test_layers_stack_and_fallthrough passed\n");
}

// MO/TG/LT from VIA carry layers 0-15; the keymap has 3 here (4 on the HHKB).
static void test_layers_beyond_keymap_ignored(void) {
    memcpy(dynamic_keymap, keymap, sizeof(keymap));
    layers_init();
    assert(layers_get_count() == 3);
    layers_on(3);
    layers_on(15);
    layers_toggle(9);
    assert(layers_get_state() == 1 && layers_get_active() == 0);
    layers_off(15);
    assert(layers_get_state() == 1);
    assert(layers_lookup_key_on_layer(7, 0, 0) == 0);
    layers_set_state(0xFFFF);
    assert(layers_get_state() == 0x7 && layers_get_active() == 2);
    assert(layers_lookup_key(0, 2) == K_X);
    layers_set_state(1U << 12);
    assert(layers_get_state() == 1 && layers_lookup_key(0, 0) == K_A);
    printf("  ✔ test_layers_beyond_keymap_ignored passed\n");
}

// Every momentary holder of a layer counts; persistent bits are separate
static void test_layers_shared_holds(void) {
    layers_init();
    // Two MO(1) keys: releasing one keeps layer 1
    layers_on(1);
    layers_on(1);
    layers_off(1);
    assert(layers_get_active() == 1);
    layers_off(1);
    assert(layers_get_state() == 1);

    // An MO release never ends a TG; a TG off never ends a hold
    layers_toggle(1);
    layers_on(1);
    layers_off(1);
    assert(layers_get_active() == 1 && layers_get_persistent_state() == 3);
    layers_on(1);
    layers_toggle(1);
    assert(layers_get_active() == 1 && layers_get_persistent_state() == 1);
    layers_off(1);
    assert(layers_get_state() == 1);

    // layers_set_state (the system layer) keeps held layers held, without latching them
    layers_on(1);
    layers_set_state(layers_get_persistent_state() | (1U << 2));
    assert(layers_get_state() == 7 && layers_get_persistent_state() == 5);
    layers_off(1);
    assert(layers_get_state() == 5);
    layers_set_state(1);

    // A release with no holder is ignored, never underflows
    layers_off(2);
    layers_on(2);
    assert(layers_get_active() == 2);
    layers_off(2);
    assert(layers_get_state() == 1);

    // Counts saturate: 300 holders end after 255 releases, and extra releases don't wrap
    for (int i = 0; i < 300; i++) layers_on(1);
    for (int i = 0; i < 254; i++) layers_off(1);
    assert(layers_get_active() == 1);
    layers_off(1);
    assert(layers_get_state() == 1);
    layers_off(1);
    assert(layers_get_state() == 1);

    // Layer Up/Down edit the persistent bits: no hold is left for a release to end
    layers_on(1);
    layers_step(true); // from held layer 1 to layer 2
    assert(layers_get_active() == 2 && layers_get_persistent_state() == 5);
    layers_off(1);
    assert(layers_get_state() == 5);
    layers_step(false);
    assert(layers_get_state() == 1);
    layers_step(false); // nothing below the base layer
    assert(layers_get_state() == 1);
    layers_step(true);
    layers_step(true);
    layers_step(true); // no layer 3 in this keymap
    assert(layers_get_state() == 7 && layers_get_active() == 2);

    // Init clears every hold and persistent bit
    layers_on(1);
    layers_init();
    assert(layers_get_state() == 1 && layers_get_persistent_state() == 1);
    layers_on(1);
    layers_off(1);
    assert(layers_get_state() == 1);
    printf("  ✔ test_layers_shared_holds passed\n");
}

static void test_layers_lock(void) {
    layers_init();
    // Lock a held layer: it outlives its key; unlock turns it off
    layers_on(1);
    layers_lock_toggle(1);
    layers_off(1);
    assert(layers_get_active() == 1);
    layers_lock_toggle(1);
    assert(layers_get_state() == 1);

    // Unlock while still held: on until the key is released
    layers_on(2);
    layers_lock_toggle(2);
    layers_lock_toggle(2);
    assert(layers_get_active() == 2);
    layers_off(2);
    assert(layers_get_state() == 1);

    // TG off drops the lock; the next Layer Lock locks again
    layers_lock_toggle(1);
    layers_toggle(1);
    assert(layers_get_state() == 1);
    layers_lock_toggle(1);
    assert(layers_get_active() == 1);
    layers_lock_toggle(1);
    assert(layers_get_state() == 1);

    // Never the base layer, nor one the keymap lacks
    layers_lock_toggle(0);
    layers_lock_toggle(5);
    assert(layers_get_state() == 1 && layers_get_persistent_state() == 1);
    printf("  ✔ test_layers_lock passed\n");
}

// DF (QMK's set_single_default_layer): the default layer moves until restart; it replaces layer 0
// in the persistent bits and is what remains when every other layer goes off. TO sets default | its layer.
static void test_layers_default(void) {
    memcpy(dynamic_keymap, keymap, sizeof(keymap));
    layers_init();
    assert(layers_get_default() == 1);
    layers_toggle(1);
    layers_set_default(2); // DF(2) with layer 1 on: 2 replaces 0, layer 1 stays
    assert(layers_get_default() == 4 && layers_get_state() == 6 && layers_get_persistent_state() == 6);
    assert(layers_get_active() == 2 && layers_lookup_key(0, 2) == K_X);
    assert(layers_lookup_key(0, 1) == 0); // transparent on 2 and 1: layer 0 is no longer below
    layers_toggle(1);
    layers_toggle(2);
    assert(layers_get_state() == 4); // every layer off: the default remains, not layer 0
    layers_toggle(2);
    assert(layers_get_state() == 4);
    layers_set_state(0);
    assert(layers_get_state() == 4);
    layers_set_state(layers_get_default() | (1U << 1)); // TO(1)
    assert(layers_get_state() == 6 && layers_get_active() == 2);
    layers_set_default(9); // a layer the keymap lacks: ignored
    assert(layers_get_default() == 4 && layers_get_state() == 6);
    layers_set_default(0); // DF(0): back to the stock base
    assert(layers_get_default() == 1 && layers_get_state() == 3 && layers_lookup_key(0, 1) == K_B);
    layers_set_default(1);
    layers_init(); // a restart forgets DF
    assert(layers_get_default() == 1 && layers_get_state() == 1);

    // The default layer stays under every other layer. TG(0) while idle does nothing, so the
    // transparent keys of a held MO(1) still reach layer 0 (as in v0.9.2)
    layers_toggle(0);
    assert(layers_get_state() == 1 && layers_get_persistent_state() == 1);
    layers_on(1);
    assert(layers_get_state() == 3 && layers_lookup_key(0, 1) == K_B);
    layers_off(1);

    // DF(1), then Layer Down on it, or TG of it: MO(2) still falls through to layer 1
    layers_set_default(1);
    layers_step(false);
    assert(layers_get_state() == 2 && layers_get_active() == 1);
    layers_on(2);
    assert(layers_get_state() == 6 && layers_lookup_key(0, 0) == K_1);
    layers_off(2);
    layers_toggle(1);
    layers_on(2);
    assert(layers_get_state() == 6 && layers_lookup_key(0, 0) == K_1);
    layers_off(2);
    layers_set_state(0); // the default layer is kept, as is a locked-then-unlocked one
    layers_lock_toggle(1);
    layers_lock_toggle(1);
    assert(layers_get_state() == 2 && layers_get_persistent_state() == 2);
    // System 2 then DF(2), DF(0) (keyboard.c re-adds layer 2): test_keyboard.c
    layers_init();
    printf("  ✔ test_layers_default passed\n");
}

// DF and TO edit the persistent bits: a layer held by MO is never latched and stays on until released
static void test_layers_default_holds(void) {
    layers_init();
    layers_on(1);          // MO(1) held
    layers_set_default(2); // DF(2)
    assert(layers_get_state() == 6 && layers_get_persistent_state() == 4);
    layers_off(1); // MO(1) released: layer 1 is off
    assert(layers_get_state() == 4);

    layers_set_default(0);
    layers_on(1);                                       // MO(1) held
    layers_set_state(layers_get_default() | (1U << 2)); // TO(2): held layer 1 stays (DMK's choice)
    assert(layers_get_state() == 7 && layers_get_active() == 2);
    layers_off(1);
    assert(layers_get_state() == 5 && layers_get_persistent_state() == 5);
    layers_init();
    printf("  ✔ test_layers_default_holds passed\n");
}

// --- Test 3: USB HID Report Engine (Zero-Queue) ---
#include "app_usb_hid.h"

static USB_HID_KeyboardReport_TypeDef s_last_sent_report;
static size_t s_send_report_count = 0;
static uint16_t s_last_consumer_report = 0;

bool USB_HID_Init(void) { return true; }
bool USB_HID_SendReport(const USB_HID_KeyboardReport_TypeDef *report) {
    s_last_sent_report = *report;
    s_send_report_count++;
    return true;
}
bool USB_HID_SendConsumerReport(uint16_t usage) {
    s_last_consumer_report = usage;
    return true;
}

#include "usb.h"
#include "usb.c"

static void test_usb_hid_reports_and_zero_queue(void) {
    usb_init();
    s_send_report_count = 0;

    // Press K_A
    usb_process_key(K_A, true);
    assert(s_send_report_count == 1);
    assert(s_last_sent_report.Keycodes[0] == K_A);
    assert(s_last_sent_report.Modifier == 0);

    // Press K_B (should add to report without clearing K_A)
    usb_process_key(K_B, true);
    assert(s_send_report_count == 2);
    assert(s_last_sent_report.Keycodes[0] == K_A);
    assert(s_last_sent_report.Keycodes[1] == K_B);

    // Press duplicate K_A (should not generate redundant USB report)
    usb_process_key(K_A, true);
    assert(s_send_report_count == 2);

    // Release K_A: the first holder's release keeps it, the last one's sends the release
    usb_process_key(K_A, false);
    assert(s_send_report_count == 2 && s_last_sent_report.Keycodes[0] == K_A);
    usb_process_key(K_A, false);
    assert(s_send_report_count == 3);
    assert(s_last_sent_report.Keycodes[0] == 0);
    assert(s_last_sent_report.Keycodes[1] == K_B);

    // Atomic composite key with modifiers (Zero-Queue batching: e.g. Ctrl+Shift+C)
    uint8_t mods = MOD_LCTRL | MOD_LSHIFT;
    usb_process_key_with_modifiers(mods, K_C, true);
    assert(s_last_sent_report.Modifier == mods);
    // Find K_C in keycodes array
    bool found_c = false;
    for (int i = 0; i < 6; i++) {
        if (s_last_sent_report.Keycodes[i] == K_C) found_c = true;
    }
    assert(found_c == true);

    // Release composite key
    usb_process_key_with_modifiers(mods, K_C, false);
    assert(s_last_sent_report.Modifier == 0);
    found_c = false;
    for (int i = 0; i < 6; i++) {
        if (s_last_sent_report.Keycodes[i] == K_C) found_c = true;
    }
    assert(found_c == false);

    // Releasing a composite key must preserve held physical modifiers
    usb_process_modifiers(MOD_LSHIFT, true);
    assert(s_last_sent_report.Modifier == MOD_LSHIFT);
    usb_process_key_with_modifiers(MOD_LSHIFT | MOD_LCTRL, K_V, true);
    assert(s_last_sent_report.Modifier == (MOD_LSHIFT | MOD_LCTRL));
    usb_process_key_with_modifiers(MOD_LSHIFT | MOD_LCTRL, K_V, false);
    assert(s_last_sent_report.Modifier == MOD_LSHIFT);
    usb_process_modifiers(MOD_LSHIFT, false);
    assert(s_last_sent_report.Modifier == 0);

    printf("  ✔ test_usb_hid_reports_and_zero_queue passed\n");
}

static void test_usb_matrix_batch(void) {
    usb_init();
    s_send_report_count = 0;
    usb_process_batched_key(K_A, true);
    usb_process_batched_key(K_B, true);
    assert(s_send_report_count == 0);
    usb_flush_batched_keys();
    assert(s_send_report_count == 1);
    assert(s_last_sent_report.Keycodes[0] == K_A && s_last_sent_report.Keycodes[1] == K_B);

    // Release and re-press of the same HID usage must survive batching.
    usb_process_batched_key(K_A, false);
    usb_process_batched_key(K_A, true);
    assert(s_send_report_count == 2 && s_last_sent_report.Keycodes[0] == 0);
    usb_flush_batched_keys();
    assert(s_send_report_count == 3 && s_last_sent_report.Keycodes[0] == K_A);

    // An immediate modifier must follow any pending ordinary key changes.
    usb_process_batched_key(K_B, false);
    usb_process_modifiers(MOD_LSHIFT, true);
    assert(s_send_report_count == 5);
    assert(s_last_sent_report.Modifier == MOD_LSHIFT && s_last_sent_report.Keycodes[1] == 0);
}

static bool report_has(uint8_t kc) {
    for (int i = 0; i < 6; i++)
        if (s_last_sent_report.Keycodes[i] == kc) return true;
    return false;
}

// A key or modifier goes up with its last holder, whichever path pressed it
static void test_usb_shared_holds(void) {
    usb_init();
    // Held Left Shift, then a Mod-Tap(LShift) hold or a sent one-shot Shift ends: Shift stays
    usb_process_key(K_LSFT, true);
    usb_process_modifiers(MOD_LSHIFT, true);
    usb_process_modifiers(MOD_LSHIFT, false);
    assert(s_last_sent_report.Modifier == MOD_LSHIFT);
    usb_process_key(K_LSFT, false);
    assert(s_last_sent_report.Modifier == 0);

    // Two modified keys with the same mod (weak mods): releasing one keeps the mod for the other
    usb_process_key_with_modifiers(MOD_RALT, K_A, true);
    usb_process_key_with_modifiers(MOD_RALT, K_B, true);
    usb_process_key_with_modifiers(MOD_RALT, K_A, false);
    assert(s_last_sent_report.Modifier == MOD_RALT && report_has(K_B) && !report_has(K_A));
    usb_process_key_with_modifiers(MOD_RALT, K_B, false);
    assert(s_last_sent_report.Modifier == 0 && !report_has(K_B));

    // A plain key and a modified key with the same keycode
    usb_process_key(K_A, true);
    usb_process_key_with_modifiers(MOD_RSHIFT, K_A, true);
    usb_process_key_with_modifiers(MOD_RSHIFT, K_A, false);
    assert(s_last_sent_report.Modifier == 0 && report_has(K_A));
    usb_process_key(K_A, false);
    assert(!report_has(K_A));

    // Two keys on the same keycode in one scan (batched)
    usb_process_batched_key(K_C, true);
    usb_process_batched_key(K_C, true);
    usb_flush_batched_keys();
    usb_process_batched_key(K_C, false);
    usb_flush_batched_keys();
    assert(report_has(K_C));
    usb_process_batched_key(K_C, false);
    usb_flush_batched_keys();
    assert(!report_has(K_C));

    // Releases with no holder are ignored, never underflow
    usb_process_key(K_D, false);
    usb_process_modifiers(MOD_LCTRL, false);
    usb_process_key_with_modifiers(MOD_LGUI, 0, false);
    usb_process_key(K_D, true);
    usb_process_modifiers(MOD_LCTRL, true);
    assert(report_has(K_D) && s_last_sent_report.Modifier == MOD_LCTRL);
    usb_process_key(K_D, false);
    usb_process_modifiers(MOD_LCTRL, false);
    assert(!report_has(K_D) && s_last_sent_report.Modifier == 0);

    // Counts saturate at 255 instead of wrapping to zero
    for (int i = 0; i < 300; i++) {
        usb_process_key(K_E, true);
        usb_process_modifiers(MOD_LALT, true);
    }
    for (int i = 0; i < 254; i++) {
        usb_process_key(K_E, false);
        usb_process_modifiers(MOD_LALT, false);
    }
    assert(report_has(K_E) && s_last_sent_report.Modifier == MOD_LALT);
    usb_process_key(K_E, false);
    usb_process_modifiers(MOD_LALT, false);
    assert(!report_has(K_E) && s_last_sent_report.Modifier == 0);

    // usb_init clears every count
    usb_process_key(K_F, true);
    usb_process_key(K_F, true);
    usb_process_modifiers(MOD_RGUI, true);
    usb_init();
    usb_process_key(K_F, true);
    usb_process_key(K_F, false);
    usb_process_modifiers(MOD_RGUI, true);
    usb_process_modifiers(MOD_RGUI, false);
    assert(!report_has(K_F) && s_last_sent_report.Modifier == 0);
    printf("  ✔ test_usb_shared_holds passed\n");
}

int main(void) {
    printf("\n=== Running ECK Host-Based C Core Unit Tests ===\n\n");

    printf("[1/3] Testing Hold-Tap subsystem...\n");
    test_hold_tap_tap_before_timeout();
    test_hold_tap_hold_after_timeout();
    test_hold_tap_layer_tap();
    test_hold_tap_custom_timeout();
    test_hold_tap_mod_mask();
    test_hold_tap_quick_tap_repeat();

    printf("\n[2/3] Testing Layers subsystem...\n");
    test_layers_stack_and_fallthrough();
    test_layers_beyond_keymap_ignored();
    test_layers_shared_holds();
    test_layers_lock();
    test_layers_default();
    test_layers_default_holds();

    printf("\n[3/3] Testing USB HID Zero-Queue subsystem...\n");
    test_usb_hid_reports_and_zero_queue();
    test_usb_matrix_batch();
    test_usb_shared_holds();

    printf("\n🎉 All C core unit tests passed successfully!\n\n");
    return 0;
}
