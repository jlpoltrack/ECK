#ifndef LAYERS_H
#define LAYERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Highest active layer index, cached for layers_get_active()
extern uint8_t layer;

// Initialize the layer subsystem and layout mapping table
void layers_init(void);

// Get the highest active layer index
uint8_t layers_get_active(void);

/* Effective layers = persistent bits (TG, TO, DF, Layer Lock, Layer Up/Down, layers_set_state)
 * | momentary holds (layers_on/layers_off, counted per layer). The default layer is always on. */

// Get the effective 16-bit layer state bitmask
uint16_t layers_get_state(void);

// Get the persistent bits only (to edit them without latching a held layer)
uint16_t layers_get_persistent_state(void);

// Set the persistent bitmask; held layers stay on until released
void layers_set_state(uint16_t state);

// Add a momentary holder of a layer; every call needs one layers_off
void layers_on(uint8_t layer_idx);

// Release one holder: the layer turns off with the last, unless persistent
void layers_off(uint8_t layer_idx);

// Toggle a layer's persistent bit
void layers_toggle(uint8_t layer_idx);

// Layer Up (true) / Layer Down (false) on the persistent bits
void layers_step(bool up);

// Default layer bitmask (layer 0 until DF), and DF: a new default layer until restart
uint16_t layers_get_default(void);
void layers_set_default(uint8_t layer_idx);

#ifdef VIAL_ENABLE
// Layer Lock: keep a layer on after its momentary key is released (again to unlock)
void layers_lock_toggle(uint8_t layer_idx);
#endif

// Get the total number of defined layers
uint8_t layers_get_count(void);

// Lookup keycode at (row, col) traversing active layers top-to-bottom
uint32_t layers_lookup_key(uint8_t row, uint8_t col);

// Lookup keycode at a specific layer index
uint32_t layers_lookup_key_on_layer(uint8_t layer_idx, uint8_t row, uint8_t col);

// Get flat key index for a given (row, col) in LAYOUT, or -1 if not mapped
int16_t keyboard_get_flat_key_index(uint8_t row, uint8_t col);

#ifdef __cplusplus
}
#endif

#endif // LAYERS_H
