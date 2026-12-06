// Key path through keyboard.c with the real layers and Vial features; other modules are stubs
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define VIAL_ENABLE
#define EC_SETTINGS_H // the settings record needs board sizes: declare only what these modules call
#include "FreeRTOS.h"
#include "config.h"
uint8_t eck_get_system(void);
uint16_t hold_tap_config_value(uint8_t id);

TickType_t g_mock_ticks;
const uint32_t keymap[3][NUM_KEYS] = {{0}};
const size_t keymap_layers = 3;

#include "layers.c"
#include "keyboard.c"
#include "vial_features.c"

via_storage_t via_storage;
vial_data_t vial_data;
QueueHandle_t matrix_queue;

// Keys sent to the host, in order
static struct { uint16_t key; bool pressed; } s_ev[32];
static size_t s_nev;
void usb_process_key(uint16_t keycode, bool pressed) {
    if (s_nev < 32) s_ev[s_nev++] = (__typeof__(s_ev[0])){keycode, pressed};
}
static bool sent(uint16_t key, bool pressed) {
    for (size_t i = 0; i < s_nev; i++) if (s_ev[i].key == key && s_ev[i].pressed == pressed) return true;
    return false;
}

static uint8_t s_system;
uint8_t eck_get_system(void) { return s_system; }
uint16_t hold_tap_config_value(uint8_t id) { (void)id; return 200; }
uint16_t to_via_keycode(uint32_t key) { return (uint16_t)key; } // basic keys only here
uint32_t from_via_keycode(uint16_t via_key) { return via_key; }

void usb_process_batched_key(uint16_t keycode, bool pressed) { usb_process_key(keycode, pressed); }
void usb_flush_batched_keys(void) {}
void usb_process_modifiers(uint8_t mod_mask, bool pressed) { (void)mod_mask; (void)pressed; }
void usb_process_key_with_modifiers(uint8_t mod_mask, uint8_t keycode, bool pressed) {
    (void)mod_mask; (void)keycode; (void)pressed;
}
uint8_t usb_get_real_mods(void) { return 0; }
uint8_t usb_get_suppressed_mods(void) { return 0; }
void usb_suppress_mods(uint8_t mod_mask) { (void)mod_mask; }
bool events_process_key(uint32_t key, bool pressed) { (void)key; (void)pressed; return false; }
bool events_matrix_change(uint8_t row, uint8_t col, bool pressed) { (void)row; (void)col; (void)pressed; return false; }
uint32_t events_map_key(uint8_t row, uint8_t col, uint32_t key) { (void)row; (void)col; return key; }
bool macros_process_key(uint32_t key, bool pressed) { (void)key; (void)pressed; return false; }
TickType_t macros_check_timeouts(TickType_t now) { (void)now; return portMAX_DELAY; }
bool macros_has_active(void) { return false; }
void hold_tap_init(void) {}
bool hold_tap_process_event(uint8_t row, uint8_t col, uint32_t key, bool pressed) {
    (void)row; (void)col; (void)key; (void)pressed; return false;
}
void hold_tap_permissive_resolve(uint8_t except_row, uint8_t except_col) { (void)except_row; (void)except_col; }
TickType_t hold_tap_check_timeouts(TickType_t now) { (void)now; return portMAX_DELAY; }
bool hold_tap_has_active(void) { return false; }
void oneshot_init(void) {}
bool oneshot_process_event(uint32_t key, bool pressed) { (void)key; (void)pressed; return false; }
void oneshot_on_key_press(uint32_t key) { (void)key; }
void oneshot_on_key_release(void) {}
void oneshot_after_key_press(void) {}
TickType_t oneshot_check_timeouts(TickType_t now) { (void)now; return portMAX_DELAY; }
bool oneshot_has_active(void) { return false; }
void via_init(void) {}
void keyboard_platform_init(void) {}
void keyboard_platform_tick(TickType_t now) { (void)now; }
TickType_t keyboard_platform_timeout(void) { return portMAX_DELAY; }
void platform_bootloader_jump(void) {}

static void reset(void) {
    memset(&via_storage, 0, sizeof(via_storage));
    memset(&vial_data, 0, sizeof(vial_data));
    keyboard_init();
    vial_features_init();
    s_system = 0;
    s_nev = 0;
}
static void key_down(uint8_t row, uint8_t col) { keyboard_handle_press(row, col); }
static void key_up(uint8_t row, uint8_t col) { handle_release(row, col, false); }

// System 2, DF(2), DF(0): layer 2 stays on, as eck_get_system() and the LED say
static void test_df_keeps_system_layer(void) {
    reset();
    dynamic_keymap[0][3] = DF(2);
    dynamic_keymap[2][4] = DF(0);
    s_system = 1;
    layers_set_state(layers_get_persistent_state() | 1U << 2); // System 2, as indicators_system.c
    key_down(1, 0);
    key_up(1, 0);
    assert(layers_get_default() == 4 && layers_get_state() == 4);
    key_down(1, 1); // layer 2's DF(0)
    key_up(1, 1);
    assert(layers_get_default() == 1 && layers_get_state() == 5);

    // System 1: DF swaps the default layer only
    s_system = 0;
    layers_set_state(layers_get_persistent_state() & ~(1U << 2));
    key_down(1, 0);
    key_up(1, 0);
    assert(layers_get_state() == 4);
    key_down(1, 1);
    key_up(1, 1);
    assert(layers_get_state() == 1);
    printf("  ✔ test_df_keeps_system_layer passed\n");
}

// A press that resolved to nothing releases nothing, whatever layers are on at its release
static void test_unresolved_press_releases_nothing(void) {
    reset();
    dynamic_keymap[0][0] = K_LSFT;
    dynamic_keymap[0][1] = K_TRNS; // nothing on the base
    dynamic_keymap[1][1] = K_LSFT;
    dynamic_keymap[0][2] = MO(1);
    key_down(0, 0); // Shift
    key_down(0, 1);
    key_down(0, 2); // MO(1): position (0, 1) is Shift now
    key_up(0, 1);
    assert(sent(K_LSFT, true) && !sent(K_LSFT, false)); // the Shift key still holds it
    key_up(0, 2);
    key_up(0, 0);
    assert(sent(K_LSFT, false));
    printf("  ✔ test_unresolved_press_releases_nothing passed\n");
}

// A key override ended by another key: its trigger's release sends nothing
static void test_key_override_ended_early(void) {
    reset();
    dynamic_keymap[0][0] = K_A;
    dynamic_keymap[0][5] = K_C;
    vial_data.ko[0] = (vial_ko_t){.trigger = K_A, .replacement = K_B, .layers = 0xFFFF, .options = KO_ENABLED};
    key_down(0, 0);
    assert(sent(K_B, true) && !sent(K_A, true));
    key_down(1, 2); // C ends the override
    assert(sent(K_B, false) && sent(K_C, true));
    key_up(0, 0);
    assert(!sent(K_A, false));
    key_up(1, 2);

    // The next press overrides again, and its own release ends it
    s_nev = 0;
    key_down(0, 0);
    key_up(0, 0);
    assert(s_nev == 2 && sent(K_B, true) && sent(K_B, false));

    // Ended by Key Override Off: same
    s_nev = 0;
    dynamic_keymap[0][4] = K_KO_OFF;
    key_down(0, 0);
    key_down(1, 1);
    key_up(1, 1);
    key_up(0, 0);
    assert(s_nev == 2 && sent(K_B, true) && sent(K_B, false));
    s_nev = 0;
    key_down(0, 0); // overrides off: a plain A
    key_up(0, 0);
    assert(s_nev == 2 && sent(K_A, true) && sent(K_A, false));
    printf("  ✔ test_key_override_ended_early passed\n");
}

int main(void) {
    test_df_keeps_system_layer();
    test_unresolved_press_releases_nothing();
    test_key_override_ended_early();
    puts("keyboard tests passed");
    return 0;
}
