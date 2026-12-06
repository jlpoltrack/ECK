// FreeRTOS includes
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include <stdbool.h>

// HAL includes
#include "app_usb_hid.h"

// General C includes
#include "stdio.h"
#include <string.h>

// Project includes
#include "config.h"
#include "keys.h"
#include "task_internal.h"
#include "usb.h"

// Standard 6KRO USB HID keyboard report size
#define KEY_REPORT_SIZE 6

// Active keyboard report cache sent to host on change
static USB_HID_KeyboardReport_TypeDef current_report;
static uint8_t s_real_mods = 0;
static uint8_t s_weak_mods = 0;
/* Holders per modifier bit and per report slot: a key goes up when its last holder releases.
 * Counts saturate at 255, so a flood of presses can't wrap them to zero. */
static uint8_t s_real_refs[8], s_weak_refs[8];
static uint8_t s_key_refs[KEY_REPORT_SIZE];

static void hold(uint8_t *count, bool pressed) {
    if (pressed) {
        if (*count != UINT8_MAX) ++*count;
    } else if (*count) {
        --*count;
    }
}

// Count a press or release of each bit in mask; returns the bits still held
static uint8_t hold_mods(uint8_t refs[8], uint8_t held, uint8_t mask, bool pressed) {
    for (unsigned i = 0; i < 8; i++) {
        if (!(mask & (1U << i))) continue;
        hold(&refs[i], pressed);
        held = refs[i] ? (uint8_t)(held | (1U << i)) : (uint8_t)(held & ~(1U << i));
    }
    return held;
}

static bool add_key_to_report(uint8_t keycode);
static bool del_key_from_report(uint8_t keycode);
static uint32_t s_batched_usages[8];
static bool s_batch_pending;

void usb_flush_batched_keys(void) {
    if (!s_batch_pending) return;
    s_batch_pending = false;
    for (unsigned i = 0; i < 8; ++i) s_batched_usages[i] = 0;
    USB_HID_SendReport(&current_report);
}

void usb_process_batched_key(uint16_t keycode, bool pressed) {
    // Keep modifier ordering and non-keyboard reports on the immediate path.
    if (keycode == 0 || keycode >= 0xe0) {
        usb_process_key(keycode, pressed);
        return;
    }
    uint32_t *seen = &s_batched_usages[keycode / 32];
    uint32_t bit = UINT32_C(1) << (keycode % 32);
    if (*seen & bit) usb_flush_batched_keys();
    bool changed = pressed ? add_key_to_report((uint8_t)keycode) : del_key_from_report((uint8_t)keycode);
    if (changed) {
        *seen |= bit;
        s_batch_pending = true;
    }
}

#ifdef VIAL_ENABLE
static uint8_t s_suppressed_mods; // held mods a key override hides from the host

uint8_t usb_get_real_mods(void) { return s_real_mods; }
uint8_t usb_get_suppressed_mods(void) { return s_suppressed_mods; }

void usb_suppress_mods(uint8_t mod_mask) {
    usb_flush_batched_keys();
    s_suppressed_mods = mod_mask;
    uint8_t combined = (uint8_t)((s_real_mods & ~s_suppressed_mods) | s_weak_mods);
    if (current_report.Modifier != combined) {
        current_report.Modifier = combined;
        USB_HID_SendReport(&current_report);
    }
}
#define REAL_MODS (s_real_mods & ~s_suppressed_mods)
#else
#define REAL_MODS s_real_mods
#endif

static bool sync_report_modifiers(void) {
    uint8_t combined = (uint8_t)(REAL_MODS | s_weak_mods);
    if (current_report.Modifier != combined) {
        current_report.Modifier = combined;
        return true;
    }
    return false;
}

static bool add_key_to_report(uint8_t keycode) {
    int empty_idx = -1;
    for (int i = 0; i < KEY_REPORT_SIZE; i++) {
        if (current_report.Keycodes[i] == keycode) {
            hold(&s_key_refs[i], true);
            return false;
        }
        if (empty_idx < 0 && current_report.Keycodes[i] == 0) {
            empty_idx = i;
        }
    }
    if (empty_idx >= 0) {
        current_report.Keycodes[empty_idx] = keycode;
        s_key_refs[empty_idx] = 1;
        return true;
    }
    return false;
}

static bool del_key_from_report(uint8_t keycode) {
    for (int i = 0; i < KEY_REPORT_SIZE; i++) {
        if (current_report.Keycodes[i] == keycode) {
            hold(&s_key_refs[i], false);
            if (s_key_refs[i]) return false; // another key still holds it
            current_report.Keycodes[i] = 0;
            return true;
        }
    }
    return false;
}

/**
 * @brief Initialize USB HID stack and clear the keyboard report and every holder count.
 */
void usb_init(void) {
    USB_HID_Init();

    s_real_mods = 0;
    s_weak_mods = 0;
    memset(s_real_refs, 0, sizeof(s_real_refs));
    memset(s_weak_refs, 0, sizeof(s_weak_refs));
    memset(s_key_refs, 0, sizeof(s_key_refs));
    current_report.ReportID = 1;
    current_report.Modifier = 0;
    current_report.Reserved = 0;
    for (int i = 0; i < KEY_REPORT_SIZE; i++) {
        current_report.Keycodes[i] = 0;
    }
}

/**
 * @brief Apply a key event to the HID report and send it if it changed (flushes any batched keys first).
 * @param keycode 16-bit USB HID / Consumer keycode.
 * @param pressed True for press, false for release.
 */
void usb_process_key(uint16_t keycode, bool pressed) {
    usb_flush_batched_keys();
    // Handle Consumer / Media keys (Volume, Play/Pause, Brightness, etc.)
    if (keycode & KEY_CONSUMER_FLAG) {
        uint16_t usage = keycode & ~KEY_CONSUMER_FLAG;
        USB_HID_SendConsumerReport(pressed ? usage : 0);
        return;
    }

    bool report_changed = false;

    if (keycode >= 0xE0 && keycode <= 0xE7) {
        uint8_t mod_bit = (uint8_t)(1U << (keycode - 0xE0));
        s_real_mods = hold_mods(s_real_refs, s_real_mods, mod_bit, pressed);
        report_changed = sync_report_modifiers();
    } else if (keycode != 0) {
        report_changed = pressed ? add_key_to_report((uint8_t)keycode) : del_key_from_report((uint8_t)keycode);
    }

    // Only send over USB if report payload changed (saves bus bandwidth)
    if (report_changed) {
        USB_HID_SendReport(&current_report);
    }
}

/**
 * @brief Batch process modifier keys: atomically update modifier bitmask and transmit to host.
 */
void usb_process_modifiers(uint8_t mod_mask, bool pressed) {
    usb_flush_batched_keys();
    if (mod_mask == 0) {
        return;
    }
    s_real_mods = hold_mods(s_real_refs, s_real_mods, mod_mask, pressed);
    if (sync_report_modifiers()) {
        USB_HID_SendReport(&current_report);
    }
}

/**
 * @brief Batch process modified key: atomically update modifiers and keycode in a single HID report.
 */
void usb_process_key_with_modifiers(uint8_t mod_mask, uint8_t keycode, bool pressed) {
    usb_flush_batched_keys();
    s_weak_mods = hold_mods(s_weak_refs, s_weak_mods, mod_mask, pressed);
    bool mod_changed = sync_report_modifiers();
    bool key_changed = false;
    if (keycode != 0) {
        key_changed = pressed ? add_key_to_report(keycode) : del_key_from_report(keycode);
    }

    if (mod_changed || key_changed) {
        USB_HID_SendReport(&current_report);
    }
}

