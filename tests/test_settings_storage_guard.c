#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "settings_storage_guard.h"

static void set_magic(uint8_t *p, uint32_t value) {
    p[0] = value;
    p[1] = value >> 8;
    p[2] = value >> 16;
    p[3] = value >> 24;
}
static bool writable(uint8_t *bytes) {
    return eck_settings_region_writable(bytes, 264, 248, 260, 264);
}
int main(void) {
    uint8_t bytes[264] = {0};
    assert(writable(bytes));
    bytes[220] = 1;
    assert(!writable(bytes));
    memset(bytes, 0, sizeof bytes);
    set_magic(bytes, 0x12345678);
    assert(!writable(bytes));
    set_magic(bytes, 0x484b4341);
    bytes[100] = 3;
    assert(writable(bytes));
    bytes[260] = 1;
    assert(!writable(bytes));
    bytes[260] = 0;
    set_magic(bytes, 0x484b4342);
    bytes[263] = 1;
    assert(!writable(bytes));
    bytes[263] = 0;
    set_magic(bytes, 0x484b4343);
    bytes[263] = 1;
    assert(writable(bytes));
    set_magic(bytes, 0x484b4344);
    assert(writable(bytes));
    set_magic(bytes, 0x484b4345);
    assert(writable(bytes));

    /* What Reset all settings left up to v0.10.0: no magic, the rest of the record in place. */
    memset(bytes, 0, sizeof bytes);
    bytes[4] = 2;
    bytes[5] = 0x05;
    bytes[6] = 0xa7;
    bytes[7] = 0xe5;
    bytes[8] = 0x8c;
    assert(!writable(bytes)); /* the region guard alone refuses it */
    assert(eck_settings_reset_record(bytes, 2, true));
    assert(!eck_settings_reset_record(bytes, 2, false)); /* CRC wrong: foreign data */
    bytes[4] = 3;
    assert(!eck_settings_reset_record(bytes, 2, true)); /* unknown version */
    bytes[4] = 0;
    assert(!eck_settings_reset_record(bytes, 2, true));
    bytes[4] = 1;
    assert(eck_settings_reset_record(bytes, 2, true));
    bytes[3] = 1;
    assert(!eck_settings_reset_record(bytes, 2, true)); /* any magic byte set: not a reset record */
    set_magic(bytes, 0x484b4345);
    assert(!eck_settings_reset_record(bytes, 2, true));
    return 0;
}
