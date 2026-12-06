#include <stdint.h>
uint16_t layers_get_state(void);
uint16_t layers_get_persistent_state(void);
void layers_set_state(uint16_t);
uint16_t layers_get_default(void);
int16_t keyboard_get_flat_key_index(uint8_t row, uint8_t col);
