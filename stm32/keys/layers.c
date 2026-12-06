#include "layers.h"
#include "FreeRTOS.h"
#include "events.h"
#include "keys.h"
#include "queue.h"
#include "usb.h"

#define DEFINE_KEYMAP
#include "config.h"

#include "via.h"

#include <string.h>

// Current highest active layer index (0..15)
uint8_t layer = 0;

// Effective layers: persistent bits | held layers
static uint16_t layer_state = 1;
// Persistent layers (TG, TO, DF, Layer Lock, Layer Up/Down, layers_set_state) stay on until turned off;
// the default layer is always one of them
static uint16_t s_persistent = 1;
// Momentary holders per layer (MO, layer-tap, one-shot layer): on until the last releases
static uint8_t s_holds[16];
#ifdef VIAL_ENABLE
static uint16_t s_locked; // Layer Lock: locked layers, each also a persistent bit
#endif
// Default layer (DF; layer 0 until then): always on, under every other layer, as QMK's
static uint16_t s_default = 1;

// Flat key index lookup table: layout_map[row][col] = flat layout index or 0xFF (unmapped)
static uint8_t layout_map[NUM_ROWS][NUM_COLS];

/**
 * @brief Fast calculation of the highest active layer index using CLZ instruction.
 * @param state Bitmask of active layers.
 * @return Highest set layer bit index (0..15).
 */
static inline uint8_t compute_active_layer(uint16_t state) {
    if (state == 0)
        return 0;
#if defined(__GNUC__) || defined(__clang__)
    // 31 - leading zeros of 16-bit value in 32-bit register
    return (uint8_t)(31 - __builtin_clz((uint32_t)state));
#else
    for (int i = 15; i >= 0; i--) {
        if (state & (1U << i)) {
            return (uint8_t)i;
        }
    }
    return 0;
#endif
}

/**
 * @brief Initialize layer stack and pre-compute 2D row/col to flat key index mapping table.
 */
void layers_init(void) {
    typedef struct {
        uint8_t r, c;
    } RC;
    static const RC layout[] = LAYOUT;
    memset(layout_map, 0xFF, sizeof(layout_map));
    for (size_t i = 0; i < sizeof(layout) / sizeof(layout[0]); i++) {
        if (layout[i].r < NUM_ROWS && layout[i].c < NUM_COLS) {
            layout_map[layout[i].r][layout[i].c] = (uint8_t)i;
        }
    }
    layer_state = s_persistent = s_default = 1;
    memset(s_holds, 0, sizeof(s_holds));
    layer = 0;
#ifdef VIAL_ENABLE
    s_locked = 0;
#endif
}

/**
 * @brief Number of layers in the runtime keymap: only these can be active or looked up.
 */
uint8_t layers_get_count(void) {
    return (uint8_t)(keymap_layers < DYNAMIC_KEYMAP_MAX_LAYERS ? keymap_layers : DYNAMIC_KEYMAP_MAX_LAYERS);
}

static uint16_t valid_layers(void) {
    return (uint16_t)((1U << layers_get_count()) - 1U);
}

/**
 * @brief Get the highest active layer index.
 */
uint8_t layers_get_active(void) {
    return layer;
}

/**
 * @brief Get the effective 16-bit layer bitmask: persistent and held layers.
 */
uint16_t layers_get_state(void) {
    return layer_state;
}

/**
 * @brief Get the persistent layers only, without the momentary holds.
 */
uint16_t layers_get_persistent_state(void) {
    return s_persistent;
}

#ifdef VIAL_ENABLE
#define DROP_STALE_LOCKS() (s_locked &= s_persistent)
#else
#define DROP_STALE_LOCKS() ((void)0)
#endif

// Recompute the effective state from the persistent bits and the holds. Nothing turns the default
// layer off (TG, Layer Down or layers_set_state on it keep it), so transparent keys reach it.
static void publish(void) {
    s_persistent |= s_default;
    uint16_t state = s_persistent;
    for (unsigned i = 0; i < 16; i++) {
        if (s_holds[i]) state |= (uint16_t)(1U << i);
    }
    layer_state = state & valid_layers();
    layer = compute_active_layer(layer_state);
    DROP_STALE_LOCKS();
}

#ifdef VIAL_ENABLE
// Layer Lock: lock makes the layer persistent, so it outlives its momentary key; unlock clears it
void layers_lock_toggle(uint8_t layer_idx) {
    if (layer_idx == 0 || layer_idx >= layers_get_count()) return;
    uint16_t bit = (uint16_t)(1U << layer_idx);
    s_locked ^= bit;
    if (s_locked & bit) s_persistent |= bit;
    else s_persistent &= (uint16_t)~bit;
    publish();
}
#endif

/**
 * @brief Set the persistent layer bitmask; held layers stay on until released.
 * @param state New 16-bit persistent bitmask; layers the keymap does not have are dropped, the
 * default layer is kept.
 */
void layers_set_state(uint16_t state) {
    s_persistent = state & valid_layers();
    publish();
}

/**
 * @brief Default layer bitmask (one bit): layer 0 until a DF key moves it.
 */
uint16_t layers_get_default(void) {
    return s_default;
}

/**
 * @brief DF: make a layer the default in place of the old one, until restart (QMK's DF).
 * Swaps the persistent bits only, so a layer held at the time is not latched.
 * @param layer_idx Layer index; one the keymap does not have is ignored.
 */
void layers_set_default(uint8_t layer_idx) {
    if (layer_idx < layers_get_count()) {
        uint16_t old = s_default;
        s_default = (uint16_t)(1U << layer_idx);
        layers_set_state((uint16_t)((s_persistent & ~old) | s_default));
    }
}

/**
 * @brief Add a momentary holder of a layer (MO, layer-tap hold, one-shot layer).
 * @param layer_idx Layer index; one the keymap does not have is ignored.
 */
void layers_on(uint8_t layer_idx) {
    if (layer_idx < layers_get_count()) {
        if (s_holds[layer_idx] != UINT8_MAX) s_holds[layer_idx]++;
        publish();
    }
}

/**
 * @brief Release one momentary holder of a layer: it turns off with the last, unless persistent.
 * @param layer_idx Layer index; one the keymap does not have is ignored.
 */
void layers_off(uint8_t layer_idx) {
    if (layer_idx < layers_get_count()) {
        if (s_holds[layer_idx]) s_holds[layer_idx]--;
        publish();
    }
}

/**
 * @brief Toggle a layer's persistent bit (TG); a held layer stays on until released. The default
 * layer stays on: TG of it does nothing (QMK's TG doesn't touch its default layer state either).
 * @param layer_idx Layer index; one the keymap does not have is ignored.
 */
void layers_toggle(uint8_t layer_idx) {
    if (layer_idx < layers_get_count()) {
        s_persistent ^= (uint16_t)(1U << layer_idx);
        publish();
    }
}

/**
 * @brief Layer Up/Down: turn on the layer above the active one, or turn the active one off,
 * as persistent state. A held active layer stays on until its key is released; Layer Down on the
 * default layer does nothing.
 */
void layers_step(bool up) {
    uint8_t active = layers_get_active();
    if (up && active + 1 < layers_get_count()) {
        layers_set_state((uint16_t)(s_persistent | (1U << (active + 1))));
    } else if (!up && active > 0) {
        layers_set_state((uint16_t)(s_persistent & ~(1U << active)));
    }
}

/**
 * @brief Translate (row, col) matrix coordinates into linear 1D layout index.
 * @param row Matrix row.
 * @param col Matrix column.
 * @return 0-based key index or -1 if unmapped.
 */
int16_t keyboard_get_flat_key_index(uint8_t row, uint8_t col) {
    if (row < NUM_ROWS && col < NUM_COLS) {
        uint8_t idx = layout_map[row][col];
        return (idx == 0xFF) ? -1 : (int16_t)idx;
    }
    return -1;
}

/**
 * @brief Look up a keycode on an explicit layer for a specific physical key position.
 * @param layer_idx Target layer.
 * @param row Matrix row.
 * @param col Matrix column.
 * @return Keycode defined on the layer, or 0 if out of bounds.
 */
uint32_t layers_lookup_key_on_layer(uint8_t layer_idx, uint8_t row, uint8_t col) {
    int16_t ki = keyboard_get_flat_key_index(row, col);
    if (ki < 0 || ki >= (int16_t)NUM_KEYS || layer_idx >= layers_get_count()) {
        return 0;
    }
    return dynamic_keymap[layer_idx][ki];
}

/**
 * @brief Resolve active keycode by scanning down the active layer stack (highest layer to base layer).
 * Transparent keys (K_TRNS / 0) fall through to the layer below; events_map_key may then rewrite it.
 * @param row Matrix row.
 * @param col Matrix column.
 * @return Resolved 32-bit keycode.
 */
uint32_t layers_lookup_key(uint8_t row, uint8_t col) {
    int16_t ki = keyboard_get_flat_key_index(row, col);
    if (ki < 0 || ki >= (int16_t)NUM_KEYS) {
        return 0;
    }

    uint16_t state = layer_state & valid_layers();
    uint8_t top_layer = compute_active_layer(state);
    for (int l = top_layer; l >= 0; l--) {
        if (!(state & (1U << l))) {
            continue;
        }
        uint32_t key = 0;
        key = dynamic_keymap[l][ki];
        if (key != 0 && key != K_TRNS) {
            return events_map_key(row, col, key);
        }
    }
    return 0;
}
