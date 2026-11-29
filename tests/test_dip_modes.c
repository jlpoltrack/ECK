#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include "keys.h"

static uint16_t state = 1;
static uint8_t dips;
uint16_t layers_get_state(void) { return state; }
int16_t keyboard_get_flat_key_index(uint8_t row, uint8_t col) { return (int16_t)(row * 15 + col); }
uint8_t dip_switch_read(void) { return dips; }
static int last_blinks;
void indicators_blink(uint8_t count) { last_blinks = count; }
static uint8_t chord_key; /* VIA setting: 0 Ctrl, 1 Alt */
uint8_t hhkb_get_chord_key(void) { return chord_key; }
#ifdef VIAL_ENABLE
static int via_toggles;
void via_mode_toggle(void) { via_toggles++; }
#endif
#include "dip_modes.c"

#define FN (1U | (1U << 1))
// Flat index -> (row, col) for the mock above.
static uint32_t map(int idx, uint32_t key) { return dip_modes_map_key((uint8_t)(idx / 15), (uint8_t)(idx % 15), key); }
static void boot(uint8_t sw) { dips = sw; state = 1; dip_modes_early_init(); }
static bool key(int idx, bool pressed) { return dip_modes_matrix_change((uint8_t)(idx / 15), (uint8_t)(idx % 15), pressed); }
#define SW(n) (1U << ((n) - 1))

int main(void) {
    // HHK mode, all OFF: Delete key sends Delete, Fn+Delete Backspace, Fn+right ◇ Stop.
    boot(0);
    assert(map(POS_DEL, K_BSPC) == K_DEL);
    assert(map(POS_DEL, K_SPC) == K_SPC);
    assert(map(POS_LGUI, K_LGUI) == K_LGUI && map(POS_LALT, K_LALT) == K_LALT);
    assert(map(POS_RGUI, K_RGUI) == K_RGUI);
    state = FN;
    assert(map(POS_DEL, K_BSPC) == K_BSPC);
    assert(map(POS_RGUI, K_RGUI) == K_STOP_KB);
    assert(map(POS_F, K_F) == K_F);

    // SW3: Delete key sends Backspace, Fn+Delete Delete.
    boot(SW(3));
    assert(map(POS_DEL, K_BSPC) == K_BSPC && map(POS_DEL, K_DEL) == K_BSPC);
    state = FN;
    assert(map(POS_DEL, K_BSPC) == K_DEL);

    // Win mode: no Stop. Mac mode: SW3 ignored, Fn+Delete forward Delete, Fn+F plain F.
    boot(SW(1));
    state = FN;
    assert(map(POS_RGUI, K_RGUI) == K_RGUI);
    boot(SW(2) | SW(3));
    assert(map(POS_DEL, K_BSPC) == K_BSPC);
    state = FN;
    assert(map(POS_DEL, K_BSPC) == K_DEL && map(POS_F, K_F) == K_F);
    assert(map(POS_F, K_M) == K_M && map(POS_RGUI, K_RGUI) == K_RGUI);
    boot(SW(1) | SW(2)); // both ON is treated as HHK
    state = FN;
    assert(map(POS_RGUI, K_RGUI) == K_STOP_KB);

    // SW4: left ◇ is Fn for the selected system; SW5 swaps Alt and ◇ on both sides.
    boot(SW(4));
    assert(map(POS_LGUI, K_LGUI) == MO(1) && map(POS_RGUI, K_RGUI) == K_RGUI);
    state = 1 | (1U << 2);
    assert(map(POS_LGUI, K_LGUI) == MO(3));
    boot(SW(5));
    assert(map(POS_LALT, K_LALT) == K_LGUI && map(POS_LGUI, K_LGUI) == K_LALT);
    assert(map(POS_RGUI, K_RGUI) == K_RALT && map(POS_RALT, K_RALT) == K_RGUI);
    assert(map(POS_LGUI, K_SPC) == K_SPC); // a VIA remap is left alone
    boot(SW(4) | SW(5));
    assert(map(POS_LGUI, K_LGUI) == MO(1) && map(POS_LALT, K_LALT) == K_LGUI);

    // Fn+Ctrl+W toggles Mac and Win/HHK by key position, blinks 2 (Mac) or 1, and is swallowed;
    // Ctrl or Fn alone pass through. The layer state doesn't matter: a keymap without MO(1) on Fn works.
    boot(0);
    assert(!key(POS_CTRL, true));
    assert(!key(POS_W, true) && !key(POS_W, false));
    assert(!key(POS_FN, true));
    assert(hhkb_fn_held() && hhkb_chord_mod_held());
    assert(key(POS_W, true));
    assert(!key(POS_FN, false)); // Fn released before W: the release is still swallowed
    assert(key(POS_W, false));
    assert(s_mode == MODE_MAC && last_blinks == 2 && map(POS_DEL, K_BSPC) == K_BSPC);
    key(POS_FN, true);
    assert(key(POS_W, true) && key(POS_W, false));
    assert(s_mode == MODE_HHK && last_blinks == 1); // DIPs select HHK, so the toggle returns to HHK
    assert(!key(POS_M, true) && !key(POS_M, false)); // Fn+Ctrl+M is no longer a chord
    assert(!key(POS_CTRL, false) && !hhkb_chord_mod_held());
    assert(!key(POS_W, true) && !key(POS_W, false));
    key(POS_FN, false);
    boot(SW(2)); // Mac DIPs: the toggle goes to Win, then back to Mac
    key(POS_FN, true);
    key(POS_CTRL, true);
    assert(key(POS_W, true) && key(POS_W, false));
    assert(s_mode == MODE_WIN && last_blinks == 1);
    assert(key(POS_W, true) && key(POS_W, false));
    assert(s_mode == MODE_MAC && last_blinks == 2);
    key(POS_CTRL, false);
    key(POS_FN, false);
    // SW4: the left ◇ is Fn for the chords too; without SW4 it is not.
    assert(!hhkb_fn_held());
    key(POS_LGUI, true);
    assert(!hhkb_fn_held());
    key(POS_LGUI, false);
    boot(SW(4));
    key(POS_LGUI, true);
    key(POS_CTRL, true);
    assert(hhkb_fn_held() && key(POS_W, true) && key(POS_W, false) && s_mode == MODE_MAC);
    key(POS_CTRL, false);
    key(POS_LGUI, false);
    // Chord key Alt (VIA setting): the chords take the left Alt, Ctrl is an ordinary key.
    chord_key = 1;
    boot(0);
    key(POS_FN, true);
    key(POS_CTRL, true);
    assert(!hhkb_chord_mod_held() && !key(POS_W, true) && !key(POS_W, false));
    key(POS_CTRL, false);
    // Alt after Fn is held back; a chord keeps it from the host, press and release.
    uint8_t r, c;
    assert(key(POS_LALT, true) && hhkb_chord_mod_held());
    assert(key(POS_W, true) && key(POS_W, false) && s_mode == MODE_MAC);
    assert(key(POS_LALT, false)); /* events.c asks for it only for a key that is no chord */
    // A key that is no chord gets the held-back Alt first, once; its release then passes.
    assert(key(POS_LALT, true));
    assert(dip_modes_take_withheld(&r, &c) && r * 15 + c == POS_LALT);
    assert(!dip_modes_take_withheld(&r, &c));
    assert(!key(POS_LALT, false));
    key(POS_FN, false);
    // Alt without Fn goes to the host as usual (and still counts for a later Fn chord).
    assert(!key(POS_LALT, true) && !dip_modes_take_withheld(&r, &c));
    key(POS_FN, true);
    assert(key(POS_W, true) && key(POS_W, false) && s_mode != MODE_MAC);
    key(POS_FN, false);
    assert(!key(POS_LALT, false));
    // SW5: the chord key follows the Alt to the left ◇.
    boot(SW(5));
    key(POS_FN, true);
    assert(!key(POS_LALT, true) && !hhkb_chord_mod_held());
    assert(!key(POS_LALT, false));
    assert(key(POS_LGUI, true) && hhkb_chord_mod_held());
    assert(key(POS_W, true) && key(POS_W, false) && s_mode == MODE_MAC);
    assert(key(POS_LGUI, false));
    key(POS_FN, false);
    chord_key = 0;
    // SW4 makes the left ◇ Fn: the chord key stays on the Alt position.
    chord_key = 1;
    boot(SW(4) | SW(5));
    key(POS_LGUI, true);
    assert(hhkb_fn_held() && key(POS_LALT, true) && hhkb_chord_mod_held());
    assert(key(POS_LALT, false));
    key(POS_LGUI, false);
    chord_key = 0;
#ifdef VIAL_ENABLE
    // Fn+Ctrl+V toggles VIA mode and is swallowed; V alone or with Fn only passes through.
    boot(0);
    assert(!key(POS_V, true) && !key(POS_V, false) && via_toggles == 0);
    key(POS_FN, true);
    assert(!key(POS_V, true) && !key(POS_V, false) && via_toggles == 0);
    key(POS_CTRL, true);
    assert(key(POS_V, true) && key(POS_V, false) && via_toggles == 1);
    key(POS_CTRL, false);
    key(POS_FN, false);
#endif
    return 0;
}
