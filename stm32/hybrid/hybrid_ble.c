/* HHKB Hybrid: send key reports to the nRF52 Bluetooth bridge (nrf52/) over SPI1 while no USB
 * host is connected or Bluetooth is selected (Fn+Ctrl+1..4). Protocol: ble_link.h. */
#ifdef HHKB_HYBRID
#include "hybrid_ble.h"
#include "hybrid.h"
#include "hybrid_power.h"
#include "hybrid_chords.h"
#include "hhkb_positions.h"

#include <string.h>
#include "matrix_scan.h" /* hhkb_get_debug_flag */
#include "usb_descriptors.h"

#include "FreeRTOS.h"
#include "app_usb_hid.h"
#include "bank1_stage.h"
#include "ble_link.h"
#include "events.h"
#include "keys.h"
#include "layers.h"
#include "queue.h"
#include "eeprom.h"
#include "fmt.h"
#include "stm32l0xx.h"
#include "task.h"
#include "task_internal.h"
#include "tusb.h"
#include "via.h"

#define CS_PIN 15U          /* PA15 */
#define POLL_MS 100U        /* status refresh while active */
#define POLL_IDLE_MS 1000U  /* ...and after IDLE_AFTER_MS without reports or link events */
#define IDLE_AFTER_MS 10000U
/* While a host is connected, so a VIA request waits at most this long: Vial gives up after
 * 500 ms, and the Mac's slave latency alone can hold the request ~330 ms (~1-2 % battery). */
#define POLL_BLE_MS 50U
#define INSTALL_QUIET_MS 30000U /* as NRF_INSTALL_QUIET_MS for USB updates (hhkb_via_controls.c) */
#define ACK_POLLS 20U       /* status polls per send attempt */
#define SEND_ATTEMPTS 10U

typedef struct {
    uint8_t type;
    uint8_t len;
    uint8_t data[8];
} link_msg_t;

static StaticQueue_t s_queue_ctl;
static uint8_t s_queue_buf[10 * sizeof(link_msg_t)]; /* the nRF52 queues 16 more */
static QueueHandle_t s_queue;
/* Newest keyboard/consumer report that found the queue full; sent once it drains. Reports
 * carry the whole state, so only the newest matters, and a failed send would look like a link
 * loss to the USB layer (it switches transport and drops the report). */
static link_msg_t s_held[2];
static volatile bool s_held_set[2];
static StaticTask_t s_task_tcb;
static StackType_t s_task_stack[128]; /* static worst case 336 B (tools/stack_depth.py, 2026-11-26) */

static volatile uint8_t s_flags;
static uint8_t s_host_leds;
static uint8_t s_seq;
static bool s_ready; /* nRF52 is answering */
static bool s_info_dirty; /* tell the nRF52 our Bank 2 CRC (BLE_LINK_CMD_STM_INFO) */
static uint8_t s_bad_replies; /* consecutive invalid replies */
/* Link health since boot, shown with the Polling Rate Monitor: frames sent, invalid replies,
 * frames given up on (their report never reached the nRF52). */
static uint32_t s_stat_frames, s_stat_bad, s_stat_lost;
static TickType_t s_last_good;   /* last valid nRF52 reply */
static TickType_t s_last_active; /* last report or status change */
#define LINK_DOWN_REPLIES 20U /* and LINK_DOWN_MS: at 1 kHz polling 20 replies is only 20 ms */
#define LINK_DOWN_MS 500U
static uint8_t s_nrf_slot; /* host slot the nRF52 reports */
static uint8_t s_bonded = 0xFF; /* bit n-1: slot n has a host (link v3+); 0xFF until known */
static uint16_t s_conn[3];      /* granted interval (1.25 ms), latency, timeout (10 ms); 0 unconnected */
static uint8_t s_upd_state;     /* BLE_LINK_UPD_ST_* the nRF52 reports */
static uint32_t s_upd_staged;
static uint8_t s_upd_buf[BLE_LINK_DATA_MAX]; /* one update frame waiting for the link task */
static uint8_t s_upd_len;
static volatile bool s_upd_pending;
static volatile bool s_upd_failed; /* the last update frame was not acknowledged */
static TickType_t s_quiet_until;   /* link watchdog paused while PFU's bootloader installs */
static bool s_release_all;         /* send empty reports once the link is up */
static bool s_installing;          /* until the restarted nRF52 is back (or the quiet time ends) */
static int16_t s_battery = -1;     /* last percent sent (-1: none), resent after a link restart */
static volatile bool s_battery_dirty;
static volatile bool s_power_off_done; /* nRF52 told to power off: the link stays idle */
static bool s_recovery;                /* PB6 held high: the nRF52 was restarted into recovery mode */

/* VIA over Bluetooth (ble_link.h v8): the link task collects a request from the status parts,
 * the USB task answers it (as it does VIA over USB), the link task sends the reply back. */
#define RAW_HOT_MS 2000U /* poll every tick this long after VIA traffic */
static uint8_t s_raw_part_buf[BLE_LINK_RAW_LEN];
static uint8_t s_raw_part_id = 0xFF; /* request id being collected */
static uint8_t s_raw_part_mask;
static uint8_t s_raw_done_id = 0xFF; /* last request handed to the USB task: never twice */
static bool s_raw_shown;             /* the last status showed a waiting request */
static TickType_t s_raw_at;          /* last VIA traffic */
static uint8_t s_raw_req[BLE_LINK_RAW_LEN];
static uint8_t s_raw_reply[BLE_LINK_RAW_LEN];
static uint8_t s_raw_id;
static volatile bool s_raw_req_ready;   /* for the USB task */
static volatile bool s_raw_reply_ready; /* for the link task */

/* STM32 images staged on the nRF52 over Bluetooth (ble_link.h v9): pulled 24 bytes at a time. */
#define BANK2_SIZE 0x10000U
static uint8_t s_pull_rx[BLE_LINK_DATA_MAX];
static bool s_pull_got;
static uint8_t s_stm_flags;   /* status data[26]: BLE_LINK_STM_* */
static bool s_stm_checked;    /* the waiting image was pulled (until the nRF52 stops offering it) */
static volatile bool s_stm_restart; /* the nRF52 asked for the install restart */
static bool s_stage_ok;       /* Bank 1 holds a checked image: */
static uint32_t s_stage_size;
static uint16_t s_stage_crc;

/* Host slot (1..4) and whether Bluetooth wins over a connected USB host (bit 8), kept in one
 * EEPROM word past ECK's settings (all zero in the stock Hybrid EEPROM). Bits 16-18 held the
 * retired Bluetooth scan rate setting; written 0, which older firmware reads as its default. */
#define SETTINGS_ADDR EEPROM_BLE_SETTINGS_ADDR
#define SETTINGS_MAGIC 0xB7000000UL
static uint8_t s_slot = 1;
static bool s_prefer_ble;

static void settings_load(void) {
    uint32_t w = *(volatile const uint32_t *)SETTINGS_ADDR;
    if ((w & 0xFF000000UL) != SETTINGS_MAGIC) return;
    uint8_t slot = (uint8_t)w;
    if (slot >= 1 && slot <= BLE_LINK_SLOTS) s_slot = slot;
    s_prefer_ble = (w >> 8) & 1U;
}

static void settings_save(void) {
    uint32_t w = SETTINGS_MAGIC | (s_prefer_ble ? 0x100U : 0) | s_slot;
    eeprom_write_word((volatile uint32_t *)SETTINGS_ADDR, w);
}

static void spi_init(void) {
    RCC->IOPENR |= RCC_IOPENR_GPIOAEN | RCC_IOPENR_GPIOBEN;
    RCC->APB2ENR |= RCC_APB2ENR_SPI1EN;
    GPIOA->BSRR = 1U << CS_PIN;
    GPIOA->MODER = (GPIOA->MODER & ~(3U << (2 * CS_PIN))) | (1U << (2 * CS_PIN));
    /* PB3 SCK, PB4 MISO, PB5 MOSI: AF0, medium speed */
    GPIOB->AFR[0] &= ~(0xFFFU << 12);
    GPIOB->OSPEEDR = (GPIOB->OSPEEDR & ~(0x3FU << 6)) | (0x15U << 6);
    GPIOB->MODER = (GPIOB->MODER & ~(0x3FU << 6)) | (0x2AU << 6);
    /* PB6 (nRF52 P0.18) low: high while the nRF52 starts selects its recovery mode */
    GPIOB->BRR = 1U << 6;
    GPIOB->MODER = (GPIOB->MODER & ~(3U << (2 * 6))) | (1U << (2 * 6));
    /* Master, mode 0, MSB first, software NSS, PCLK2/16: 2 MHz (1 MHz on batteries) */
    SPI1->CR1 = SPI_CR1_MSTR | SPI_CR1_SSM | SPI_CR1_SSI | (3U << SPI_CR1_BR_Pos);
    SPI1->CR1 |= SPI_CR1_SPE;
}

static uint8_t spi_byte(uint8_t out) {
    while (!(SPI1->SR & SPI_SR_TXE)) {}
    *(volatile uint8_t *)&SPI1->DR = out;
    while (!(SPI1->SR & SPI_SR_RXNE)) {}
    return (uint8_t)SPI1->DR;
}

/* Gathers a waiting VIA request from the status parts; hands it to the USB task once whole. */
static void raw_collect(const ble_link_frame_t *rx) {
    s_raw_shown = rx->len >= 26 && (rx->data[17] & BLE_LINK_RAW_VALID);
    if (!s_raw_shown) {
        /* Nothing waiting: the next request is new even if its id repeats (nRF52 restart, wrap). */
        s_raw_part_mask = 0;
        s_raw_done_id = 0xFF;
        return;
    }
    s_raw_at = xTaskGetTickCount();
    uint8_t id = (rx->data[17] >> 2) & 0x1FU, part = rx->data[17] & 3U;
    if (id == s_raw_done_id) return; /* answered or being answered */
    if (id != s_raw_part_id) {
        s_raw_part_id = id;
        s_raw_part_mask = 0;
    }
    memcpy(&s_raw_part_buf[part * BLE_LINK_RAW_PART], &rx->data[18], BLE_LINK_RAW_PART);
    s_raw_part_mask |= (uint8_t)(1U << part);
    if (s_raw_part_mask != 0xFU || s_raw_req_ready || s_raw_reply_ready) return; /* else wait */
    memcpy(s_raw_req, s_raw_part_buf, sizeof(s_raw_req));
    s_raw_id = id;
    s_raw_done_id = id;
    s_raw_req_ready = true;
    usb_notify_task();
}

/* One 32-byte exchange. Returns true and updates the cached status if the reply is valid. */
static bool transact(const ble_link_frame_t *tx, ble_link_frame_t *rx) {
    const uint8_t *out = (const uint8_t *)tx;
    uint8_t *in = (uint8_t *)rx;
    GPIOA->BRR = 1U << CS_PIN;
    hybrid_delay_us(60); /* CSN setup for the nRF52 SPIS; was a ~45-50 us counted loop */
    for (unsigned i = 0; i < BLE_LINK_FRAME_LEN; i++) in[i] = spi_byte(out[i]);
    while (SPI1->SR & SPI_SR_BSY) {}
    GPIOA->BSRR = 1U << CS_PIN;
    if (rx->magic != BLE_LINK_MAGIC_TO_STM || (rx->type != BLE_LINK_STATUS && rx->type != BLE_LINK_DATA) ||
        rx->check != ble_link_check(rx)) {
        /* nRF52 busy (answers 0xFF) or absent: after a run of these, stop routing keys to it. */
        s_stat_bad++;
        s_raw_shown = false; /* a silent nRF52 must not keep the 1 kHz VIA polling going */
        if (s_bad_replies < LINK_DOWN_REPLIES) s_bad_replies++;
        if (s_ready && s_bad_replies == LINK_DOWN_REPLIES &&
            (TickType_t)(xTaskGetTickCount() - s_last_good) >= pdMS_TO_TICKS(LINK_DOWN_MS)) {
            s_ready = false;
            s_flags = 0;
        }
        return false;
    }
    s_bad_replies = 0;
    s_last_good = xTaskGetTickCount();
    if (rx->type == BLE_LINK_DATA) { /* the answer to a BLE_LINK_PULL */
        memcpy(s_pull_rx, rx->data, sizeof(s_pull_rx));
        s_pull_got = true;
        return true;
    }
    static bool boot_status = true;
    if (boot_status) {
        boot_status = false;
        /* Left in update mode by an aborted update (SoftDevice off): only a reset brings it back. */
        if (rx->data[6] != BLE_LINK_UPD_ST_IDLE) {
            hybrid_nrf_reset();
            return false;
        }
    }
    bool first = !s_ready; /* the nRF52 prepared this reply before it started: bonds may be stale */
    if (first) {
        s_installing = false; /* back after the reset, not a reply still in flight before it */
        s_seq = rx->seq; /* continue after the nRF52's last accepted frame */
        if (s_battery >= 0) s_battery_dirty = true;
        s_release_all = true;
        s_info_dirty = true;
    }
    s_ready = true;
    if (rx->data[0] != s_flags) s_last_active = xTaskGetTickCount();
    if (rx->data[0] & ~s_flags & BLE_LINK_ST_HOST_REJECTED) hybrid_power_host_rejected();
    if ((rx->data[0] & BLE_LINK_ST_INSTALLING) && !s_installing) {
        /* A Bluetooth update restarts it into PFU's bootloader: don't reset it while that installs. */
        s_quiet_until = xTaskGetTickCount() + pdMS_TO_TICKS(INSTALL_QUIET_MS);
        s_installing = true;
    }
    s_flags = rx->data[0];
    s_nrf_slot = rx->data[4];
    if (rx->data[2] >= 3 && !first && !(s_flags & BLE_LINK_ST_RECOVERY)) s_bonded = rx->data[5];
    if (rx->len >= 11) {
        s_upd_state = rx->data[6];
        memcpy(&s_upd_staged, &rx->data[7], sizeof(s_upd_staged));
    }
    if (rx->len >= 17) {
        taskENTER_CRITICAL(); /* hybrid_ble_conn_str reads it from the USB task */
        memcpy(s_conn, &rx->data[11], sizeof(s_conn));
        taskEXIT_CRITICAL();
    }
    raw_collect(rx);
    s_stm_flags = rx->len >= 27 ? rx->data[26] : 0;
    if (s_stm_flags & BLE_LINK_STM_RESTART) s_stm_restart = true;
    if (rx->data[1] != s_host_leds) {
        s_host_leds = rx->data[1];
        if ((s_flags & BLE_LINK_ST_CONNECTED) && (s_prefer_ble || !tud_mounted())) events_hid_leds(s_host_leds);
    }
    return true;
}

static void frame_fill(ble_link_frame_t *f, uint8_t seq, uint8_t type, const uint8_t *data, uint8_t len) {
    memset(f, 0, sizeof(*f));
    f->magic = BLE_LINK_MAGIC_TO_NRF;
    f->seq = seq;
    f->type = type;
    f->len = len;
    if (len) memcpy(f->data, data, len);
    f->check = ble_link_check(f);
}

static void poll(ble_link_frame_t *rx) {
    ble_link_frame_t nop;
    frame_fill(&nop, 0, BLE_LINK_NOP, NULL, 0);
    transact(&nop, rx);
}

/* Send one frame and wait until the nRF52 reports it accepted. A refused frame (queue full)
 * is resent without using up an attempt, for at most QUEUE_WAIT_MS. */
#define QUEUE_WAIT_MS 500U
/* Update and VIA frames come back to back: wait ~0.3 ms for the nRF52 to re-arm, not a whole tick. */
static void link_gap(bool fast) {
    if (fast) {
        hybrid_delay_us(750); /* was a ~0.6-0.7 ms counted loop */
    } else {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

static bool send_frame(uint8_t type, const uint8_t *data, uint8_t len) {
    bool fast = type == BLE_LINK_UPDATE || type == BLE_LINK_RAW;
    ble_link_frame_t f, rx;
    s_seq = (uint8_t)(s_seq + 1U) ? (uint8_t)(s_seq + 1U) : 1U;
    frame_fill(&f, s_seq, type, data, len);
    s_stat_frames++;
    TickType_t start = xTaskGetTickCount();
    unsigned attempt = 0;
    while (attempt < SEND_ATTEMPTS && s_ready) {
        /* The nRF52 drops a frame it was not armed for (reply 0xFF): resend on the next tick. */
        if (!transact(&f, &rx)) {
            attempt++;
            link_gap(fast);
            continue;
        }
        bool refused = false;
        for (unsigned i = 0; i < (fast ? ACK_POLLS * 4U : ACK_POLLS); i++) {
            link_gap(fast);
            ble_link_frame_t nop;
            frame_fill(&nop, 0, BLE_LINK_NOP, NULL, 0);
            if (!transact(&nop, &rx)) continue;
            if (rx.seq == s_seq) return true;
            if (rx.data[0] & BLE_LINK_ST_QUEUE_FULL) {
                refused = true;
                break;
            }
        }
        if (!refused || xTaskGetTickCount() - start >= pdMS_TO_TICKS(QUEUE_WAIT_MS)) attempt++;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    s_stat_lost++;
    return false;
}

static void send(const link_msg_t *m) {
    (void)send_frame(m->type, m->data, m->len);
}

/* One BLE_LINK_PULL: the nRF52 answers the exchange after it with a DATA frame (the frame's
 * acknowledgement); a lost one is asked for again. */
static bool pull(uint32_t off, uint8_t out[BLE_LINK_PULL_LEN]) {
    uint8_t d[3] = {(uint8_t)off, (uint8_t)(off >> 8), (uint8_t)(off >> 16)};
    for (unsigned attempt = 0; attempt < 3; attempt++) {
        s_pull_got = false;
        if (!send_frame(BLE_LINK_PULL, d, sizeof(d))) continue;
        if (s_pull_got && memcmp(s_pull_rx, d, sizeof(d)) == 0) {
            memcpy(out, &s_pull_rx[3], BLE_LINK_PULL_LEN);
            return true;
        }
    }
    return false;
}

static uint16_t crc16_mcrf4xx(uint16_t crc, const uint8_t *p, uint32_t n) {
    while (n--) {
        crc ^= *p++;
        for (unsigned b = 0; b < 8; b++) crc = (crc & 1U) ? (uint16_t)((crc >> 1) ^ 0x8408U) : (uint16_t)(crc >> 1);
    }
    return crc;
}

/* Bank 1 staging (eeprom.h): the image from FLASH_STAGE_MIN; the boot stub copies it to Bank 2. */
static bool stage_erase(void) {
    for (uint32_t a = FLASH_STAGE_MIN; a < FLASH_STAGE_END; a += 128U) {
        if (!flash_stage_erase_page(a)) return false;
    }
    return true;
}

/* The staged image names this model and layout (KEYBOARD_NAME with its NUL, as in USB descriptors). */
static bool stage_same_model(uint32_t size) {
    static const char name[] = KEYBOARD_NAME;
    const uint8_t *p = (const uint8_t *)FLASH_STAGE_MIN;
    for (uint32_t i = 0; i + sizeof(name) <= size; i++) {
        if (p[i] == (uint8_t)name[0] && memcmp(&p[i], name, sizeof(name)) == 0) return true;
    }
    return false;
}

/* A boot stub that installs staged images holds STAGE_MAGIC (its header check); older ones don't. */
static bool stub_installs(void) {
    for (uint32_t a = 0x08000000UL; a < 0x08000C00UL; a += 4U) {
        if (*(const uint32_t *)a == STAGE_MAGIC) return true;
    }
    return false;
}

/* Pulls the staged image into Bank 1, then checks Bank 1 against the .hfb's Bank 2 CRC (image +
 * 0xFF padding to 64 KB, as the boot stub checks Bank 2); reports the result to the nRF52. */
static void stm_image_check(void) {
    s_stage_ok = false;
    static uint8_t buf[BLE_LINK_PULL_LEN]; /* static: the link task's stack is small (link task only) */
    static uint32_t half[16];
    /* 1 no info, 2 size, 3 transfer, 4 CRC, 5 erase, 6 write, 7 stub, 8 model or layout */
    uint8_t res[2] = {BLE_LINK_CMD_STM_RESULT, 7};
    if (!stub_installs()) goto done;
    res[1] = 1;
    if (!pull(BLE_LINK_PULL_INFO, buf)) goto done;
    uint32_t size;
    uint16_t want;
    memcpy(&size, buf, sizeof(size));
    memcpy(&want, &buf[4], sizeof(want));
    res[1] = 2;
    if (!size || size > STAGE_MAX || (size & 3U)) goto done; /* the stub copies whole words */
    res[1] = 5;
    if (!stage_erase()) goto done;
    uint32_t fill = 0, at = FLASH_STAGE_MIN;
    for (uint32_t off = 0; off < size; off += BLE_LINK_PULL_LEN) {
        res[1] = 3;
        if (!pull(off, buf)) goto done;
        uint32_t n = size - off < BLE_LINK_PULL_LEN ? size - off : BLE_LINK_PULL_LEN;
        for (uint32_t i = 0; i < n; i++) {
            ((uint8_t *)half)[fill++] = buf[i];
            if (fill == sizeof(half) || off + i + 1U == size) {
                memset((uint8_t *)half + fill, 0xFF, sizeof(half) - fill);
                res[1] = 6;
                if (!flash_stage_write_half(at, half)) goto done;
                at += sizeof(half);
                fill = 0;
            }
        }
    }
    uint16_t crc = crc16_mcrf4xx(0xFFFF, (const uint8_t *)FLASH_STAGE_MIN, size);
    memset(buf, 0xFF, sizeof(buf));
    for (uint32_t pad = BANK2_SIZE - size; pad;) {
        uint32_t n = pad < sizeof(buf) ? pad : sizeof(buf);
        crc = crc16_mcrf4xx(crc, buf, n);
        pad -= n;
    }
    res[1] = crc != want ? 4 : !stage_same_model(size) ? 8 : 0;
    s_stage_ok = res[1] == 0;
    s_stage_size = size;
    s_stage_crc = crc;
done:
    (void)send_frame(BLE_LINK_COMMAND, res, sizeof(res));
}

/* Install restart: the header tells the boot stub to copy Bank 1 to Bank 2 (bank1_stage.h). */
static void stage_install(void) {
    static uint32_t hdr[16]; /* static: the link task's stack is small */
    hdr[0] = STAGE_MAGIC;
    hdr[1] = s_stage_size;
    hdr[2] = s_stage_crc;
    hdr[3] = stage_hdr_check(s_stage_size, s_stage_crc);
    for (unsigned i = 4; i < 16U; i++) hdr[i] = 0xFFFFFFFFU;
    if (flash_stage_write_half(STAGE_HDR, hdr)) platform_system_reset();
    (void)flash_stage_erase_page(STAGE_HDR); /* a partial header never installs */
    s_stage_ok = false;
}

/* A header an older ECK stub didn't act on: never install it later. Only ours (magic) or under a stub
 * that installs: PFU's Bank 1 may hold code in that page (its only boot path between install steps). */
static void stage_clear_stale(void) {
    const volatile uint32_t *h = (const volatile uint32_t *)STAGE_HDR;
    if (h[0] == STAGE_MAGIC || (stub_installs() && (h[0] | h[1] | h[2] | h[3])))
        (void)flash_stage_erase_page(STAGE_HDR);
}

/* The USB task's VIA reply, in two halves; a lost one makes the host ask again. */
static void raw_reply_send(void) {
    uint8_t buf[1 + BLE_LINK_RAW_HALF];
    for (uint8_t half = 0; half < 2U; half++) {
        buf[0] = (uint8_t)(s_raw_id << 1 | half);
        memcpy(&buf[1], &s_raw_reply[half * BLE_LINK_RAW_HALF], BLE_LINK_RAW_HALF);
        if (!send_frame(BLE_LINK_RAW, buf, sizeof(buf))) break;
    }
    s_raw_at = xTaskGetTickCount();
    s_last_active = s_raw_at;
    s_raw_reply_ready = false;
}

#define FIRST_USE_MS 3000U
#define LINK_RESET_MS 5000U    /* no valid reply for this long: restart the nRF52 */
#define LINK_RESET_GAP_MS 30000U

/* Restart a silent nRF52 through PD2, or one in recovery mode nobody asked for (PFU's Bank 1 raises
 * PB6 too), at most once per LINK_RESET_GAP_MS. */
#define STRAY_RECOVERY_RESETS 3U /* then leave it: P0.18 may not follow PB6 */
static void link_watchdog(void) {
    static TickType_t last_reset;
    static uint8_t stray_resets;
    TickType_t now = xTaskGetTickCount();
    bool stray_recovery = s_ready && (s_flags & BLE_LINK_ST_RECOVERY) && !s_recovery && !s_upd_pending &&
                          s_upd_state == BLE_LINK_UPD_ST_IDLE && stray_resets < STRAY_RECOVERY_RESETS;
    if (!stray_recovery && (TickType_t)(now - s_last_good) < pdMS_TO_TICKS(LINK_RESET_MS)) return;
    if ((int32_t)(s_quiet_until - now) > 0) return;
    if (last_reset && (TickType_t)(now - last_reset) < pdMS_TO_TICKS(LINK_RESET_GAP_MS)) return;
    last_reset = now;
    if (stray_recovery) stray_resets++;
    if (s_recovery) { /* a silent recovery mode: fall back to normal mode */
        s_recovery = false;
        GPIOB->BRR = 1U << 6;
    }
    s_flags = 0;
    hybrid_nrf_reset();
}

/* An nRF52 that a power-off left in System OFF answers nothing: wake it with a pin reset. The
 * power-off marks it in RAM that survives the reset ending OFF, so that reset comes at once. */
#define BOOT_ANSWER_MS 500U
#define NRF_OFF_MAGIC 0x4E4F4646UL /* "NOFF" */
static uint32_t s_nrf_off_mark __attribute__((section(".noinit")));
#define OFF_READY_MS 2000U
static void wait_ready(uint32_t ms) {
    TickType_t start = xTaskGetTickCount();
    while (!s_ready && (TickType_t)(xTaskGetTickCount() - start) < pdMS_TO_TICKS(ms)) {
        ble_link_frame_t rx;
        poll(&rx);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void link_boot(void) {
    bool was_off = s_nrf_off_mark == NRF_OFF_MAGIC;
    s_nrf_off_mark = 0;
    if (!was_off) wait_ready(BOOT_ANSWER_MS);
    if (!s_ready) hybrid_nrf_reset();
    s_bad_replies = 0;
    s_last_good = xTaskGetTickCount();
}

#ifdef HHKB_HYBRID_TEST_CMD
/* Bench automation over SWD (tools/bench/hybrid_cmd.py): write {BLE_LINK_CMD_*, arg, nonzero}. */
volatile uint8_t g_hybrid_test_cmd[3];
#endif

static void link_task(void *arg) {
    (void)arg;
    spi_init();
    stage_clear_stale();
    bool first_use_checked = false;
    link_boot();
    TickType_t stats_at = xTaskGetTickCount();
    for (;;) {
        link_watchdog();
        if (xTaskGetTickCount() - stats_at >= pdMS_TO_TICKS(1000)) {
            stats_at = xTaskGetTickCount();
            if (hhkb_get_debug_flag(DEBUG_FLAG_RATE))
                debug_console_printf("[LINK] frames=%lu bad=%lu lost=%lu ready=%u\r\n", (unsigned long)s_stat_frames,
                                     (unsigned long)s_stat_bad, (unsigned long)s_stat_lost, (unsigned)s_ready);
        }
        /* Stock first use: no host paired and no USB host, so pair slot 1 right away. */
        bool recovery = (s_flags & BLE_LINK_ST_RECOVERY) != 0; /* takes update frames only */
        if (!first_use_checked && s_ready && !recovery && xTaskGetTickCount() > pdMS_TO_TICKS(FIRST_USE_MS)) {
            first_use_checked = true;
            if (s_bonded == 0 && !tud_mounted()) {
                uint8_t slot = 1;
                s_slot = slot;
                link_msg_t pair = {.type = BLE_LINK_COMMAND, .len = 2, .data = {BLE_LINK_CMD_PAIR, slot}};
                send(&pair);
            }
        }
        if (s_ready && !recovery && s_nrf_slot != s_slot) { /* after our boot or an nRF52 restart */
            link_msg_t sel = {.type = BLE_LINK_COMMAND, .len = 2, .data = {BLE_LINK_CMD_SELECT_SLOT, s_slot}};
            send(&sel);
        }
#ifdef HHKB_HYBRID_TEST_CMD
        if (g_hybrid_test_cmd[2]) {
            link_msg_t t = {.type = BLE_LINK_COMMAND, .len = 2, .data = {g_hybrid_test_cmd[0], g_hybrid_test_cmd[1]}};
            g_hybrid_test_cmd[2] = 0;
            if ((t.data[0] == BLE_LINK_CMD_PAIR || t.data[0] == BLE_LINK_CMD_SELECT_SLOT) && t.data[1] >= 1 &&
                t.data[1] <= BLE_LINK_SLOTS) {
                s_slot = t.data[1]; /* as the key path does, or the slot check below undoes it */
            }
            send(&t);
        }
#endif
        if (s_upd_pending) {
            s_upd_failed = !send_frame(BLE_LINK_UPDATE, s_upd_buf, s_upd_len);
            s_upd_pending = false;
            continue;
        }
        if (s_ready && s_release_all) {
            /* Keys held across an STM32 reset would stay down on the host. */
            s_release_all = false;
            link_msg_t k = {.type = BLE_LINK_KEYBOARD, .len = 8};
            link_msg_t c = {.type = BLE_LINK_CONSUMER, .len = 2};
            send(&k);
            vTaskDelay(pdMS_TO_TICKS(1));
            send(&c);
            vTaskDelay(pdMS_TO_TICKS(1));
        }
        if (s_ready && s_info_dirty) { /* hosts confirm a Bluetooth install by it */
            s_info_dirty = false;
            uint32_t tag = *(const volatile uint32_t *)BOOT_TAG_CRC;
            link_msg_t info = {.type = BLE_LINK_COMMAND, .len = 3,
                               .data = {BLE_LINK_CMD_STM_INFO, (uint8_t)tag, (uint8_t)(tag >> 8)}};
            send(&info);
        }
        if (s_ready && s_battery_dirty) {
            s_battery_dirty = false;
            link_msg_t b = {.type = BLE_LINK_BATTERY, .len = 1, .data = {(uint8_t)s_battery}};
            send(&b);
        }
        if (s_raw_reply_ready) {
            raw_reply_send();
            continue;
        }
        if (!(s_stm_flags & BLE_LINK_STM_READY)) s_stm_checked = false;
        if (s_ready && (s_stm_flags & BLE_LINK_STM_READY) && !s_stm_checked) {
            s_stm_checked = true;
            stm_image_check();
            continue;
        }
        if (s_stm_restart) {
            s_stm_restart = false;
            if (s_stage_ok) stage_install();
        }
        link_msg_t m;
        if ((s_held_set[0] || s_held_set[1]) && uxQueueMessagesWaiting(s_queue) == 0) {
            for (int i = 0; i < 2; i++) {
                taskENTER_CRITICAL();
                bool set = s_held_set[i];
                m = s_held[i];
                s_held_set[i] = false;
                taskEXIT_CRITICAL();
                if (set) {
                    send(&m);
                    vTaskDelay(pdMS_TO_TICKS(1));
                }
            }
            continue;
        }
        /* Poll slowly when idle: both chips then sleep between polls. */
        bool busy = (TickType_t)(xTaskGetTickCount() - s_last_active) < pdMS_TO_TICKS(IDLE_AFTER_MS) ||
                    (s_flags & (BLE_LINK_ST_PAIRING | BLE_LINK_ST_PASSKEY)) || !s_ready || s_upd_state;
        bool raw_hot = s_raw_shown || (s_raw_at && (TickType_t)(xTaskGetTickCount() - s_raw_at) < pdMS_TO_TICKS(RAW_HOT_MS));
        uint32_t poll_ms = (s_flags & BLE_LINK_ST_CONNECTED) ? POLL_BLE_MS : busy ? POLL_MS : POLL_IDLE_MS;
        TickType_t wait = raw_hot ? 1U : pdMS_TO_TICKS(poll_ms);
        if (xQueueReceive(s_queue, &m, wait) == pdTRUE) {
            if (m.type == BLE_LINK_NOP) continue; /* only a wake-up (update frame waiting) */
            bool off = m.type == BLE_LINK_COMMAND && m.data[0] == BLE_LINK_CMD_POWER_OFF;
            if (off && (s_recovery || (s_flags & BLE_LINK_ST_RECOVERY))) {
                /* Recovery mode ignores power-off and never sleeps: restart it normally first. */
                s_recovery = false;
                GPIOB->BRR = 1U << 6;
                s_flags = 0;
                s_ready = false;
                hybrid_nrf_reset();
            }
            if (off) wait_ready(OFF_READY_MS); /* an nRF52 still booting must hear it too */
            if (!send_frame(m.type, m.data, m.len) && off) {
                vTaskDelay(pdMS_TO_TICKS(20));
                wait_ready(OFF_READY_MS); /* not taken (still starting?): one more try */
                (void)send_frame(m.type, m.data, m.len);
            }
            if (off) {
                s_ready = false; /* keys and the watchdog leave the nRF52 alone from now on */
                s_nrf_off_mark = NRF_OFF_MAGIC;
                s_power_off_done = true;
                for (;;) vTaskDelay(portMAX_DELAY);
            }
            vTaskDelay(pdMS_TO_TICKS(1)); /* let the nRF52 re-arm its SPI slave */
        } else {
            ble_link_frame_t rx;
            poll(&rx);
            if (!raw_hot && (s_flags & BLE_LINK_ST_CONNECTED)) {
                /* Each reply is the status prepared after the previous exchange: a second one
                 * shows a VIA request that came in since then, a poll period sooner. */
                vTaskDelay(1);
                poll(&rx);
            }
        }
    }
}

bool hybrid_ble_update_submit(const uint8_t *data, uint8_t len) {
    if (s_upd_pending || !s_ready || len == 0 || len > BLE_LINK_DATA_MAX) return false;
    memcpy(s_upd_buf, data, len);
    s_upd_len = len;
    s_last_active = xTaskGetTickCount();
    s_upd_pending = true;
    xQueueSend(s_queue, &(link_msg_t){.type = BLE_LINK_NOP}, 0); /* wake the link task */
    return true;
}

bool hybrid_ble_stm32_updating(void) {
    return s_ready && (s_stm_flags & BLE_LINK_BUPD_STM32);
}

bool hybrid_ble_update_active(void) {
    if (s_installing && (int32_t)(s_quiet_until - xTaskGetTickCount()) <= 0) s_installing = false;
    return s_upd_pending || s_upd_state != BLE_LINK_UPD_ST_IDLE || s_installing ||
           (s_ready && (s_stm_flags & BLE_LINK_BUPD_ACTIVE));
}

void hybrid_ble_update_status(uint8_t *state, uint32_t *staged, bool *pending, bool *failed) {
    *state = s_upd_state;
    *staged = s_upd_staged;
    *pending = s_upd_pending;
    *failed = s_upd_failed;
}

void hybrid_ble_nrf_restart(uint32_t quiet_ms, bool recovery) {
    s_quiet_until = xTaskGetTickCount() + pdMS_TO_TICKS(quiet_ms);
    s_upd_state = 0;
    s_installing = true;
    s_recovery = recovery;
    s_flags = 0; /* no stale recovery flag while the chip restarts */
    if (recovery) GPIOB->BSRR = 1U << 6; /* held until the next normal restart */
    else GPIOB->BRR = 1U << 6;
    hybrid_nrf_reset();
}

static bool enqueue(uint8_t type, const void *data, uint8_t len) {
    /* The nRF52 drops reports while no host is secured, so the polled flag need not gate them. */
    if (!s_queue || !s_ready) return false;
    s_last_active = xTaskGetTickCount();
    link_msg_t m = {.type = type, .len = len};
    memcpy(m.data, data, len);
    int slot = type == BLE_LINK_KEYBOARD ? 0 : 1;
    taskENTER_CRITICAL();
    bool queued = !s_held_set[slot] && xQueueSend(s_queue, &m, 0) == pdTRUE; /* keeps the order */
    if (!queued) {
        s_held[slot] = m;
        s_held_set[slot] = true;
    }
    taskEXIT_CRITICAL();
    if (!queued) xQueueSend(s_queue, &(link_msg_t){.type = BLE_LINK_NOP}, 0); /* wake the link task */
    return true;
}

/* Overrides the weak USB-layer hooks: used while no USB host is connected or Bluetooth is selected. */
bool hid_alt_send_keyboard(const USB_HID_KeyboardReport_TypeDef *report) {
    uint8_t r[8] = {report->Modifier, 0};
    memcpy(&r[2], report->Keycodes, 6);
    return enqueue(BLE_LINK_KEYBOARD, r, sizeof(r));
}

bool hid_alt_send_consumer(uint16_t usage) {
    uint8_t r[2] = {(uint8_t)usage, (uint8_t)(usage >> 8)};
    return enqueue(BLE_LINK_CONSUMER, r, sizeof(r));
}

#define VIA_CUSTOM_SET 0x07
#define VIA_BOOTLOADER_JUMP_ID 0x0B
#define VIA_ID_NRF_UPDATE 30 /* hhkb_via_controls.c */

/* Over Bluetooth, VIA can't update the nRF52 (it stops the radio carrying the update) or jump
 * to the bootloader (it needs USB): those get VIA's "unhandled" reply. */
static bool raw_refused(const uint8_t *req) {
    return req[0] == VIA_BOOTLOADER_JUMP_ID || (req[0] == VIA_CUSTOM_SET && req[1] == 0 && req[2] == VIA_ID_NRF_UPDATE);
}

/* USB task: answers a VIA request from Bluetooth, so it never runs alongside one from USB. */
void hid_alt_task(void) {
    if (!s_raw_req_ready) return;
    if (raw_refused(s_raw_req)) {
        memcpy(s_raw_reply, s_raw_req, sizeof(s_raw_reply));
        s_raw_reply[0] = 0xFF;
    } else {
        via_process_packet(s_raw_req, s_raw_reply);
    }
    s_raw_reply_ready = true; /* before freeing the request: raw_collect waits for both */
    s_raw_req_ready = false;
    if (s_queue) xQueueSend(s_queue, &(link_msg_t){.type = BLE_LINK_NOP}, 0); /* wake the link task */
}


bool hybrid_ble_battery(uint8_t percent) {
    taskENTER_CRITICAL();
    s_battery = percent;
    s_battery_dirty = true;
    taskEXIT_CRITICAL();
    return true;
}

uint8_t hybrid_ble_flags(void) {
    return s_flags;
}

/* "7.5 ms, latency 30, 6 s" as the host granted it, or "not connected" (VIA, 28 bytes). */
void hybrid_ble_conn_str(char *out, size_t max) {
    uint16_t c[3];
    taskENTER_CRITICAL();
    memcpy(c, s_conn, sizeof(c));
    taskEXIT_CRITICAL();
    if (!(s_flags & BLE_LINK_ST_CONNECTED) || !c[0]) {
        fmt_snprintf(out, max, "not connected");
        return;
    }
    uint32_t us = c[0] * 1250U, frac = us % 1000U / 10U; /* 1.25 ms units: 0, 25, 50 or 75 */
    char ms[12];
    if (frac) fmt_snprintf(ms, sizeof(ms), "%lu.%lu", (unsigned long)(us / 1000U), (unsigned long)(frac % 10U ? frac : frac / 10U));
    else fmt_snprintf(ms, sizeof(ms), "%lu", (unsigned long)(us / 1000U));
    fmt_snprintf(out, max, "%s ms, latency %u, %u.%u s", ms, (unsigned)c[1], (unsigned)(c[2] / 100U),
                 (unsigned)(c[2] % 100U / 10U));
}

uint8_t hybrid_ble_slot(void) {
    return s_slot;
}

bool hid_alt_preferred(void) {
    return s_prefer_ble;
}

bool hybrid_ble_transport_active(void) {
    return s_prefer_ble || !tud_mounted();
}

bool hybrid_usb_asleep(void) {
    return !s_prefer_ble && usb_host_asleep();
}


/* Stock Hybrid chords (hybrid_chords.h), detected by key position so a VIA remap of Fn,
 * Ctrl or the number row cannot break them. */
#define STANDBY_MS 600000U
#define FLASH_MS 1000U
#define MAX_SWALLOWED 4U

static uint32_t s_swallowed[MAX_SWALLOWED]; /* passkey keycodes whose release is swallowed too */
static uint64_t s_chord_keys; /* chord keys (by position) whose release is swallowed too */
static bool s_delete_held, s_delete_swallowed;
static bool s_pair_standby;
static TickType_t s_standby_at;
static TickType_t s_flash_at = 0; /* LED: 1 s on after start-up or a pairing cancel */
static uint8_t s_passkey[6];
static uint8_t s_passkey_len;

static bool command(uint8_t cmd, const uint8_t *arg, uint8_t arg_len) {
    if (!s_queue || arg_len > 7) return false;
    link_msg_t m = {.type = BLE_LINK_COMMAND, .len = (uint8_t)(1U + arg_len), .data = {cmd}};
    if (arg_len) memcpy(&m.data[1], arg, arg_len);
    return xQueueSend(s_queue, &m, 0) == pdTRUE;
}

bool hybrid_ble_power_off(void) {
    return command(BLE_LINK_CMD_POWER_OFF, NULL, 0);
}

bool hybrid_ble_power_off_done(void) {
    return s_power_off_done;
}

static void flash_led(void) {
    s_flash_at = xTaskGetTickCount();
}

static void swallow(uint32_t key) {
    for (unsigned i = 0; i < MAX_SWALLOWED; i++) {
        if (!s_swallowed[i]) {
            s_swallowed[i] = key;
            return;
        }
    }
}

static bool release_swallowed(uint32_t key) {
    for (unsigned i = 0; i < MAX_SWALLOWED; i++) {
        if (key && s_swallowed[i] == key) {
            s_swallowed[i] = 0;
            return true;
        }
    }
    return false;
}

/* While the host shows a passkey, digits, Backspace and Return go to the nRF52, not the host. */
static bool passkey_key(uint32_t key) {
    if (!(s_flags & BLE_LINK_ST_PASSKEY)) {
        s_passkey_len = 0;
        return false;
    }
    if (key >= K_1 && key <= K_0) {
        if (s_passkey_len < sizeof(s_passkey)) s_passkey[s_passkey_len++] = (uint8_t)(key == K_0 ? '0' : '1' + (key - K_1));
    } else if (key == K_BSPC || key == K_DEL) {
        if (s_passkey_len) s_passkey_len--;
    } else if (key == K_ENT || key == K_KP_ENTER) {
        if (s_passkey_len == sizeof(s_passkey)) command(BLE_LINK_CMD_PASSKEY, s_passkey, sizeof(s_passkey));
        s_passkey_len = 0;
    } else {
        return false;
    }
    return true;
}

static bool chord(int pos) {
    if (s_pair_standby && (TickType_t)(xTaskGetTickCount() - s_standby_at) > pdMS_TO_TICKS(STANDBY_MS)) {
        s_pair_standby = false;
    }
    uint8_t slot = 0;
    switch (hybrid_chord(pos, hhkb_chord_mod_held(), s_delete_held, s_pair_standby,
                         (s_flags & BLE_LINK_ST_PAIRING) != 0, &slot)) {
    case CHORD_DELETE:
        command(BLE_LINK_CMD_DELETE_SLOT, &slot, 1);
        hybrid_power_confirm_forget();
        s_pair_standby = false;
        break;
    case CHORD_PAIR:
        s_slot = slot;
        s_prefer_ble = true;
        command(BLE_LINK_CMD_PAIR, &slot, 1);
        s_pair_standby = false;
        break;
    case CHORD_SELECT:
        s_slot = slot;
        s_prefer_ble = true;
        if (s_queue) xQueueSend(s_queue, &(link_msg_t){.type = BLE_LINK_NOP}, 0); /* tell the nRF52 now */
        hybrid_power_show_slot();
        s_pair_standby = false;
        break;
    case CHORD_USB:
        s_prefer_ble = false;
        s_pair_standby = false;
        hybrid_power_show_slot();
        break;
    case CHORD_STANDBY:
        s_pair_standby = true;
        s_standby_at = xTaskGetTickCount();
        break;
    case CHORD_CANCEL:
        s_pair_standby = false;
        command(BLE_LINK_CMD_PAIR_CANCEL, NULL, 0);
        flash_led();
        break;
    case CHORD_CLEAR_ALL:
        s_pair_standby = false;
        command(BLE_LINK_CMD_CLEAR_BONDS, NULL, 0);
        hybrid_power_confirm_forget();
        break;
    case CHORD_ARM_UPDATE: /* not on low batteries: an update must not run them flat */
        if (hybrid_power_update_ok()) command(BLE_LINK_CMD_UPD_ARM, NULL, 0);
        hybrid_power_update_armed(hybrid_power_update_ok());
        return true; /* nothing to save */
    default:
        return false;
    }
    settings_save();
    return true;
}

bool hybrid_ble_process_key(uint32_t key, bool pressed) {
    if (!pressed) return release_swallowed(key);
    if (!passkey_key(key)) return false;
    swallow(key);
    return true;
}

/* Fn+Ctrl chords by position, never reaching the host. The Delete key also counts for the delete
 * chords; in pairing standby it never reaches the host either. */
bool hybrid_ble_matrix_change(uint8_t row, uint8_t col, bool pressed) {
    int16_t pos = keyboard_get_flat_key_index(row, col);
    if (pos < 0 || pos >= 64) return false;
    if (pos == POS_DEL) {
        s_delete_held = pressed;
        if (pressed) s_delete_swallowed = s_pair_standby;
        bool swallowed = s_delete_swallowed;
        if (!pressed) s_delete_swallowed = false;
        return swallowed;
    }
    uint64_t bit = (uint64_t)1 << pos;
    if (!pressed) {
        if (!(s_chord_keys & bit)) return false;
        s_chord_keys &= ~bit;
        return true;
    }
    if (!hhkb_fn_held() || !chord(pos)) return false;
    s_chord_keys |= bit;
    return true;
}

/* 1 s on after start-up or a pairing cancel, 4 blinks/s while pairing or waiting for a passkey,
 * 2 blinks/s in pairing standby; otherwise off (no light while reconnecting or connected). */
bool hybrid_ble_status_led(TickType_t now) {
    if ((TickType_t)(now - s_flash_at) < pdMS_TO_TICKS(FLASH_MS)) return true;
    if (s_flags & (BLE_LINK_ST_PAIRING | BLE_LINK_ST_PASSKEY)) return (now / pdMS_TO_TICKS(125)) & 1U;
    return s_pair_standby && ((now / pdMS_TO_TICKS(250)) & 1U);
}

void hybrid_ble_early_init(void) {
    settings_load();
    s_queue = xQueueCreateStatic(sizeof(s_queue_buf) / sizeof(link_msg_t), sizeof(link_msg_t), s_queue_buf,
                                 &s_queue_ctl);
#ifdef HHKB_ADC_DIAGNOSTICS
    stack_diag_register(STACK_DIAG_BLE, s_task_stack, sizeof(s_task_stack) / sizeof(StackType_t));
#endif
    xTaskCreateStatic(link_task, "ble", sizeof(s_task_stack) / sizeof(StackType_t), NULL, TASK_PRIO_USBD,
                      s_task_stack, &s_task_tcb);
}
#endif
