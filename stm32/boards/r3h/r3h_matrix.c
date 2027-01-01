/* Realforce R3 Hybrid US TKL (R3HD11) matrix scan: 16 mux channels x 6 drive lines,
 * one ADC reading per key on PC5 (ADC_IN15).
 * Pins and per-key sequence verified from stock R3HD_verA017.rfb (docs/r3h-hardware.md). */
#include "matrix_scan.h"
#include "ec_settings.h"
#include "rapid_trigger.h"
#include "stm32l0xx.h"
#include "stm32l0xx_ll_adc.h"

#ifndef R3H_SETTLE_US
#define R3H_SETTLE_US 14U /* stock 0x23 loops @ 16 MHz (~13-15 us) */
#endif
#ifndef R3H_STROBE_US
#define R3H_STROBE_US 2U  /* stock 5 loops @ 16 MHz (~2 us) */
#endif
#ifndef R3H_SAMPLE_US
#define R3H_SAMPLE_US 9U  /* stock 0x17 loops @ 16 MHz (~9 us) */
#endif

/* Drive lines (rows) on GPIOA: PA0-PA5 (PA6-PA7 unused on TKL). */
static uint16_t s_row_pin[MATRIX_ROWS] = {
    1U << 0, 1U << 1, 1U << 2, 1U << 3, 1U << 4, 1U << 5
};
#define ROW_PINS_ALL   0x00FFU /* PA0-PA7 */
#define PIN_CTRL       (1U << 8)  /* PA8: sample gate (R3S equivalent: PC11) */
#define PIN_DISCHARGE  (1U << 9)  /* PA9: peak-hold discharge (R3S equivalent: PC5) */
#define PIN_PWR_BUTTON (1U << 10) /* PA10: physical power button, active low */
#define PIN_NRF_CS     (1U << 15) /* PA15: nRF52 SPI CS, idle high */

/* Analog mux and AFE power on GPIOC. */
#define MUX_ADDR_MASK ((1U << 14) | (1U << 15) | (1U << 0)) /* PC14 (bit 0), PC15 (bit 1), PC0 (bit 2) */
#define MUX1_EN       (1U << 1)  /* PC1, low = on: columns 0-7 */
#define MUX2_EN       (1U << 2)  /* PC2, low = on: columns 8-15 */
#define PIN_NRF_RST   (1U << 10) /* PC10: nRF52 reset/wake, kept low in USB-only mode */
#define PIN_AFE_POWER (1U << 13) /* PC13: capacitive front-end supply, high = on */
#define ADC_GPIO_PIN  5U         /* PC5 = ADC_IN15 */
#define ADC_CHANNEL   15U

static uint16_t s_raw[MATRIX_COLS][MATRIX_ROWS];
static uint8_t s_col_rows[MATRIX_COLS];  /* rows with a key, per column (from LAYOUT) */
static uint32_t s_col_addr[MATRIX_COLS]; /* GPIOC BSRR value for mux channel per column */
#define BOOT_REST_SKIP  24U              /* ~100 ms before averaging: AFE supply reaches thermal/DC equilibrium */
#define BOOT_REST_SCANS 16U
static uint32_t s_boot_sum[MATRIX_COLS][MATRIX_ROWS];
static uint8_t s_boot_scans;
static bool s_recovery; /* recovery keys or power button held at start-up */

bool board_recovery_requested(void) { return s_recovery; }
#ifdef ECK_ADC_DIAGNOSTICS
static volatile uint16_t s_masked_max_us;
#endif

static inline void delay_us_nop(uint32_t us) {
    for (volatile uint32_t i = 0; i < us * 6; i++) __NOP();
}

static inline void scan_wait_since(uint16_t start, uint16_t us) {
    uint16_t ticks = us * ECK_SCAN_TIMER_TICKS_PER_US;
    while ((uint16_t)(TIM2->CNT - start) < ticks) {}
}
#define scan_delay_us(us) scan_wait_since((uint16_t)TIM2->CNT, (us))

static inline uint16_t adc_read_sample(void) {
    uint32_t timeout = 5000;
    while ((ADC1->CR & ADC_CR_ADSTP) && --timeout);
    ADC1->ISR = ADC_ISR_EOC;
    ADC1->CR |= ADC_CR_ADSTART;
    timeout = 5000;
    while (!(ADC1->ISR & ADC_ISR_EOC) && --timeout);
    if (!timeout) return ADC_TIMED_OUT;
    return (uint16_t)(ADC1->DR & 0x0FFF);
}

/* Mux address of channel ch (0-7): bit 0 on PC14, bit 1 on PC15, bit 2 on PC0. */
static inline uint32_t mux_addr_bsrr(uint8_t ch) {
    uint32_t set = ((ch & 1U) << 14) | (((ch >> 1) & 1U) << 15) | (((ch >> 2) & 1U) << 0);
    return set | ((MUX_ADDR_MASK & ~set) << 16);
}

static void set_mode_output(GPIO_TypeDef *port, uint32_t mask) {
    for (uint32_t pin = 0; pin < 16; pin++) {
        if (!(mask & (1U << pin))) continue;
        port->MODER = (port->MODER & ~(3U << (pin * 2))) | (1U << (pin * 2));
        port->OTYPER &= ~(1U << pin);
        port->OSPEEDR |= 3U << (pin * 2);
        port->PUPDR &= ~(3U << (pin * 2));
    }
}

void eck_matrix_hardware_init(void) {
    RCC->IOPENR |= RCC_IOPENR_GPIOAEN | RCC_IOPENR_GPIOBEN | RCC_IOPENR_GPIOCEN;

    static const uint8_t layout[][2] = LAYOUT; /* {row, col} */
    for (unsigned i = 0; i < sizeof(layout) / sizeof(layout[0]); i++) {
        s_col_rows[layout[i][1]] |= (uint8_t)(1U << layout[i][0]);
    }
    for (uint8_t col = 0; col < MATRIX_COLS; col++) {
        s_col_addr[col] = mux_addr_bsrr(col & 7U);
    }

    /* Keep nRF52 unselected and quiet in USB-only mode (PA15 CS high, PC10 reset/wake low).
     * Keep drive lines PA0-PA7 high as stock scan_start (0x080198a8) leaves them between scans. */
    GPIOA->BSRR = PIN_NRF_CS | ROW_PINS_ALL | PIN_CTRL | PIN_DISCHARGE;
    set_mode_output(GPIOA, ROW_PINS_ALL | PIN_DISCHARGE | PIN_CTRL | PIN_NRF_CS);

    /* Power button PA10 as input with pull-up (stock active low): holding it while plugging USB
     * also triggers ST DFU recovery, as on the HHKB Hybrid. */
    GPIOA->MODER &= ~(3U << (10U * 2));
    GPIOA->PUPDR = (GPIOA->PUPDR & ~(3U << (10U * 2))) | (1U << (10U * 2));

    /* Analog mux, nRF reset, and AFE power on GPIOC (mux 1 enabled, mux 2 disabled, AFE on). */
    GPIOC->BRR = MUX_ADDR_MASK | MUX1_EN | PIN_NRF_RST;
    GPIOC->BSRR = PIN_AFE_POWER | MUX2_EN;
    set_mode_output(GPIOC, MUX_ADDR_MASK | MUX1_EN | MUX2_EN | PIN_NRF_RST | PIN_AFE_POWER);

    /* Capacitive sense input PC5 -> ADC_IN15 (analog mode, no pull). */
    GPIOC->MODER |= 3U << (ADC_GPIO_PIN * 2);
    GPIOC->PUPDR &= ~(3U << (ADC_GPIO_PIN * 2));

    RCC->APB2ENR |= RCC_APB2ENR_ADC1EN;
    RCC->APB2RSTR |= RCC_APB2RSTR_ADC1RST;
    RCC->APB2RSTR &= ~RCC_APB2RSTR_ADC1RST;
    ADC1->CR |= ADC_CR_ADVREGEN;
    delay_us_nop(2000); /* ADC regulator + PC13 AFE supply settle */
    ADC1->CR |= ADC_CR_ADCAL;
    uint32_t cal_timeout = 100000;
    while ((ADC1->CR & ADC_CR_ADCAL) && --cal_timeout);
    ADC1->CFGR1 = 0;
    ADC1->CFGR2 = SystemCoreClock < 32000000U ? LL_ADC_CLOCK_SYNC_PCLK_DIV1 : LL_ADC_CLOCK_SYNC_PCLK_DIV2;
    ADC1->CHSELR = 1U << ADC_CHANNEL;
    ADC1->SMPR = 0; /* 1.5 ADC clock cycles, as stock */
    ADC1->ISR = ADC_ISR_ADRDY;
    ADC1->CR |= ADC_CR_ADEN;
    uint32_t rdy_timeout = 100000;
    while (!(ADC1->ISR & ADC_ISR_ADRDY) && --rdy_timeout);

    /* Power button held at reset requests DFU recovery immediately after boot scans. */
    if ((GPIOA->IDR & PIN_PWR_BUTTON) == 0U) {
        s_recovery = true;
    }

    eck_calibration_load();
}

static inline __attribute__((always_inline)) void key_result(matrix_row_t m[], uint8_t col, uint8_t row,
        uint16_t val, const rt_cfg_t *cfg, bool *changed) {
    rt_key_t *key = &s_rt_keys[col][row];
    bool is_pressed;
    if (val <= key->reset_raw) {
        key->ext = 0;
        key->down = false;
        key->latched = false;
        is_pressed = false;
    } else {
        is_pressed = rt_update(key, cfg, val);
    }
    matrix_row_t prev = m[row];
    if (is_pressed) m[row] |= (1U << col);
    else m[row] &= ~(1U << col);
    if (m[row] != prev) *changed = true;
}

static void column_report(const matrix_row_t m[], uint8_t col, bool capture, bool peaks, bool debug) {
    bool boot = s_boot_scans >= BOOT_REST_SKIP && s_boot_scans < BOOT_REST_SKIP + BOOT_REST_SCANS;
    if (!capture && !peaks && !debug && !boot) return;
    for (uint8_t row = 0; row < MATRIX_ROWS; row++) {
        if (!(s_col_rows[col] & (1U << row))) continue;
        uint16_t val = s_raw[col][row];
        if (boot) s_boot_sum[col][row] += val;
        if (capture) eck_cal_accumulate_baseline(col, row, val);
        if (peaks) eck_cal_record_peak(col, row, val);
        if (debug) eck_debug_feed_sample(col, row, val, rt_normalize(&s_rt_keys[col][row], val),
                                          (m[row] & (1U << col)) != 0);
    }
}

/* Per key, matching stock 0x08018FD0: PA9 (discharge) and PA8 (ctrl) high, settle, PA9 low,
 * PA[row] low, strobe wait, PA8 low, sample wait, ADC_IN15 convert, restore rows + PA9 + PA8 high. */
__attribute__((section(".RamFunc"), optimize("O2")))
bool eck_matrix_scan_raw(matrix_row_t current_matrix[]) {
    if (!(RCC->APB1ENR & RCC_APB1ENR_TIM2EN)) return false;
    eck_record_matrix_scan();

    bool capture = eck_cal_is_capturing_baseline();
    bool is_calibrating = eck_is_calibrating();
    rt_cfg_t scan_cfg = eck_get_scan_cfg();
    uint32_t primask = __get_PRIMASK();
    bool debug = eck_get_debug_flag(DEBUG_FLAG_TOPRE) && !primask;
    bool record_peaks = is_calibrating && !capture && !primask;
    bool changed = false;

    /* Scan start as stock: rows PA0-PA7 high (unselected), PA8 high, PC13 AFE power high. */
    GPIOC->BSRR = PIN_AFE_POWER;
    GPIOA->BSRR = ROW_PINS_ALL | PIN_CTRL;
    for (uint8_t col = 0; col < MATRIX_COLS; col++) {
        uint8_t rows = s_col_rows[col];
        if (!rows) continue;
        if (col == 0) GPIOC->BSRR = MUX2_EN | (MUX1_EN << 16);
        if (col == 8) GPIOC->BSRR = MUX1_EN | (MUX2_EN << 16);
        __disable_irq();
#ifdef ECK_ADC_DIAGNOSTICS
        uint16_t masked_start = (uint16_t)TIM2->CNT;
#endif
        GPIOA->BSRR = PIN_DISCHARGE | PIN_CTRL;
        GPIOC->BSRR = s_col_addr[col];
        uint16_t start = (uint16_t)TIM2->CNT;
        int8_t prev_row = -1;
        uint16_t prev_val = 0;
        for (uint8_t row = 0; row < MATRIX_ROWS; row++) {
            if (!(rows & (1U << row))) continue;
            if (prev_row >= 0) key_result(current_matrix, col, (uint8_t)prev_row, prev_val, &scan_cfg, &changed);
            scan_wait_since(start, R3H_SETTLE_US);
            GPIOA->BRR = PIN_DISCHARGE;
            GPIOA->BRR = s_row_pin[row];
            scan_delay_us(R3H_STROBE_US);
            GPIOA->BRR = PIN_CTRL;
            scan_delay_us(R3H_SAMPLE_US);
            uint16_t val = adc_read_sample();
            GPIOA->BSRR = ROW_PINS_ALL | PIN_DISCHARGE | PIN_CTRL; /* next key's discharge starts */
            start = (uint16_t)TIM2->CNT;
            if (val == ADC_TIMED_OUT) {
                prev_row = -1;
                continue;
            }
            s_raw[col][row] = val;
            prev_row = (int8_t)row;
            prev_val = val;
        }
        if (prev_row >= 0) key_result(current_matrix, col, (uint8_t)prev_row, prev_val, &scan_cfg, &changed);
#ifdef ECK_ADC_DIAGNOSTICS
        uint16_t us = (uint16_t)((uint16_t)TIM2->CNT - masked_start) / ECK_SCAN_TIMER_TICKS_PER_US;
        if (us > s_masked_max_us) s_masked_max_us = us;
#endif
        __set_PRIMASK(primask);
        column_report(current_matrix, col, capture, record_peaks, debug);
    }
    /* Leave rows, PA8, PA9, and PC13 high between scans as stock does (0x08019950 runs only on sleep),
     * preventing a 0->3.3V row-bus step transient on col 0 row 0 at the start of the next scan. */
    GPIOA->BSRR = ROW_PINS_ALL | PIN_CTRL | PIN_DISCHARGE;
    GPIOC->BSRR = MUX2_EN | (MUX1_EN << 16);

    if (capture) eck_cal_decrement_samples();
    if (s_boot_scans < BOOT_REST_SKIP + BOOT_REST_SCANS) {
        s_boot_scans++;
        if (s_boot_scans == BOOT_REST_SKIP + BOOT_REST_SCANS) {
            for (uint8_t c = 0; c < MATRIX_COLS; c++)
                for (uint8_t r = 0; r < MATRIX_ROWS; r++)
                    if (s_col_rows[c] & (1U << r)) ec_boot_rest(c, r, (uint16_t)(s_boot_sum[c][r] / BOOT_REST_SCANS));
            static const uint8_t keys[][2] = BOARD_RECOVERY_KEYS;
            bool keys_held = true;
            for (unsigned k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
                keys_held = keys_held && (s_boot_sum[keys[k][0]][keys[k][1]] / BOOT_REST_SCANS >= BOARD_RECOVERY_MIN);
            }
            if (keys_held) s_recovery = true;
        }
    }
    return changed;
}

#ifdef ECK_ADC_DIAGNOSTICS
void eck_adc_diag_read(uint8_t kind, uint8_t first, uint8_t *out) {
    if (kind == 4) {
        out[0] = (uint8_t)s_masked_max_us;
        out[1] = (uint8_t)(s_masked_max_us >> 8);
        s_masked_max_us = 0;
#ifdef ECK_SCAN_DIAGNOSTICS
        uint16_t full = eck_take_full_scan_peak_us();
        out[2] = (uint8_t)full;
        out[3] = (uint8_t)(full >> 8);
        uint32_t missed;
        eck_get_scan_diagnostics(NULL, NULL, NULL, &missed, NULL);
        out[4] = (uint8_t)missed;
        out[5] = (uint8_t)(missed >> 8);
#endif
        return;
    }
    uint8_t n = 0;
    for (uint16_t i = first; i < MATRIX_COLS * MATRIX_ROWS && n < 13; i++, n++) {
        const rt_key_t *k = &s_rt_keys[i / MATRIX_ROWS][i % MATRIX_ROWS];
        uint16_t raw = s_raw[i / MATRIX_ROWS][i % MATRIX_ROWS];
        uint16_t v = kind == 0 ? rt_normalize(k, raw) : kind == 1 ? raw : kind == 2 ? k->base
                   : (uint16_t)(k->scale ? ((uint32_t)RT_FULL_SCALE << 16) / k->scale : 0);
        out[2 * n] = (uint8_t)v;
        out[2 * n + 1] = (uint8_t)(v >> 8);
    }
}
#endif
