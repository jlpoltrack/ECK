#include <assert.h>
#include <stdio.h>
#include "FreeRTOS.h"
#include "keys.h"
#include "oneshot.h"
#include "macros.h"

TickType_t g_mock_ticks;
// Holds as layers.c and usb.c count them: every press needs one release
static int layer_holds[16], mod_holds, mod_down, mod_up;
void layers_on(uint8_t layer) { ++layer_holds[layer]; }
void layers_off(uint8_t layer) {
    assert(layer_holds[layer] > 0); // a release without its press
    --layer_holds[layer];
}
void keyboard_send_key(uint16_t key, bool pressed) {
    (void)key;
    (void)pressed;
}
void keyboard_send_modifiers(uint8_t mask, bool pressed) {
    assert(mask == 1);
    if (pressed) {
        ++mod_down;
        ++mod_holds;
    } else {
        assert(mod_holds > 0); // a release without its press: would drop a held Ctrl
        ++mod_up;
        --mod_holds;
    }
}
static int macro_sent = -1;
void via_macro_send(uint8_t id) { macro_sent = id; }
bool via_macro_has_active(void) { return macro_sent >= 0; }
TickType_t via_macro_check_timeouts(TickType_t now) { return now == 100 ? 25 : portMAX_DELAY; }

static void tap_os(uint32_t key) {
    assert(oneshot_process_event(key, true));
    g_mock_ticks += 10;
    assert(oneshot_process_event(key, false));
}

static void tap_key(void) {
    oneshot_on_key_press(K_A);
    oneshot_on_key_release();
}

// Lazy one-shot mods are released only if they were sent
static void test_oneshot_mods_sent(void) {
    oneshot_init();
    mod_down = mod_up = mod_holds = 0;
    g_mock_ticks = 1000;
    tap_os(OS(K_LCTL));
    g_mock_ticks += 2000; // expires before any key: nothing was sent, so nothing to release
    oneshot_check_timeouts(g_mock_ticks);
    assert(!oneshot_has_active() && mod_down == 0 && mod_up == 0);

    // Held one-shot Ctrl with two keys: one press, one release
    assert(oneshot_process_event(OS(K_LCTL), true));
    tap_key();
    tap_key();
    g_mock_ticks += 300;
    assert(oneshot_process_event(OS(K_LCTL), false));
    assert(mod_down == 1 && mod_up == 1 && mod_holds == 0);

    // A second press of the same one-shot after its mod went out: released once, then again lazy
    assert(oneshot_process_event(OS(K_LCTL), true));
    tap_key();
    assert(oneshot_process_event(OS(K_LCTL), true));
    assert(mod_holds == 0);
    tap_key();
    assert(mod_holds == 1);
    g_mock_ticks += 300;
    assert(oneshot_process_event(OS(K_LCTL), false));
    assert(mod_holds == 0 && mod_down == mod_up);
    puts("  oneshot mods_sent passed");
}

// A one-shot layer pressed again while active keeps one hold, not two
static void test_oneshot_layer_repress(void) {
    oneshot_init();
    g_mock_ticks = 5000;
    tap_os(OS_LAYER(2));
    assert(layer_holds[2] == 1);
    tap_os(OS_LAYER(2));
    assert(layer_holds[2] == 1);
    tap_key();
    assert(layer_holds[2] == 0 && !oneshot_has_active());
    puts("  oneshot layer re-press passed");
}

int main(void) {
    oneshot_init();
    assert(oneshot_process_event(OS_LAYER(2), true));
    assert(layer_holds[2] == 1);
    g_mock_ticks = 10;
    assert(oneshot_process_event(OS_LAYER(2), false));
    assert(oneshot_has_active());
    oneshot_on_key_press(K_A);
    oneshot_on_key_release();
    assert(layer_holds[2] == 0);
    assert(!oneshot_has_active());
    assert(OS_SHIFT == OS(K_LSFT) && OS_CTRL == OS(K_LCTL)); // mask aliases are one-shot mods
    // Layer keys, TO and DF too, leave a pending one-shot for the next key
    assert(!oneshot_should_consume(MO(1)) && !oneshot_should_consume(TO(1)) && !oneshot_should_consume(DF(2)));
    assert(oneshot_should_consume(K_A));
    assert(oneshot_process_event(OS(K_LCTL), true));
    g_mock_ticks = 20;
    assert(oneshot_process_event(OS(K_LCTL), false));
    oneshot_on_key_press(K_A);
    assert(mod_down == 1 && mod_up == 1);
    test_oneshot_mods_sent();
    test_oneshot_layer_repress();
    assert(!macros_has_active());
    assert(macros_process_key(M(3), false) && macro_sent == -1);
    assert(macros_process_key(M(3), true) && macro_sent == 3);
    assert(macros_has_active());
    assert(macros_check_timeouts(100) == 25);
    assert(macros_check_timeouts(125) == portMAX_DELAY);
    assert(!macros_process_key(K_A, true));
    puts("oneshot and macro tests passed");
    return 0;
}
