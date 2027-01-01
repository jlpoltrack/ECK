/* Realforce R3 Hybrid (R3HD11) indicators: four RGB LEDs on GPIOB.
 * PB9 enables the LED rail (active high); PB12-PB15 select Num, Caps, Scroll and Mode;
 * PB2 red, PB10 green, PB11 blue are the shared colour lines; all active high
 * (verified from stock R3HD_verA017.rfb, docs/r3h-hardware.md). */
#include "board.h"
#include "board_config.h"
#include "ec_settings.h"
#include "stm32l0xx.h"

#define LED_PWR_EN (1U << 9)  /* PB9 */
#define RED        (1U << 2)  /* PB2 (stock bit 2) */
#define GREEN      (1U << 10) /* PB10 (stock bit 1) */
#define BLUE       (1U << 11) /* PB11 (stock bit 0) */
#define COLOUR_ALL (RED | GREEN | BLUE)
#define SELECT_ALL ((1U << 12) | (1U << 13) | (1U << 14) | (1U << 15))
#define LED_PINS_ALL (LED_PWR_EN | COLOUR_ALL | SELECT_ALL)
#define MODE_SLOT  3U
#define NOTIFY_COLOUR BLUE
#define LEVEL_TICKS 200U
#define CCR1_OF(level) ((level) * LEVEL_TICKS - 1U)

static const uint32_t k_select[4] = {1U << 12, 1U << 13, 1U << 14, 1U << 15}; /* Num, Caps, Scroll, Mode */
static volatile uint32_t s_colour[4];

void TIM21_IRQHandler(void) {
    uint32_t sr = TIM21->SR;
    TIM21->SR = ~sr;
    if (sr & TIM_SR_CC1IF) GPIOB->BRR = SELECT_ALL | COLOUR_ALL;
    if (sr & TIM_SR_UIF) {
        static uint8_t slot;
        slot = (uint8_t)((slot + 1U) & 3U);
        uint32_t on = s_colour[slot] ? (LED_PWR_EN | k_select[slot] | s_colour[slot]) : 0U;
        GPIOB->BSRR = on | ((LED_PINS_ALL & ~on) << 16);
    }
}

void board_leds_init(void) {
    RCC->IOPENR |= RCC_IOPENR_GPIOBEN;
    GPIOB->BRR = LED_PINS_ALL;
    static const uint8_t pins[] = {2, 9, 10, 11, 12, 13, 14, 15};
    for (unsigned i = 0; i < sizeof(pins); i++) {
        uint32_t pin = pins[i];
        GPIOB->MODER = (GPIOB->MODER & ~(3U << (pin * 2))) | (1U << (pin * 2));
        GPIOB->OTYPER &= ~(1U << pin);
        GPIOB->PUPDR &= ~(3U << (pin * 2));
    }
    RCC->APB2ENR |= RCC_APB2ENR_TIM21EN;
    TIM21->PSC = SystemCoreClock / 1000000U - 1U; /* 1 MHz */
    TIM21->ARR = 999U;                            /* 1 kHz */
    TIM21->CCR1 = CCR1_OF(BOARD_LED_LEVEL_DEFAULT);
    TIM21->DIER = TIM_DIER_UIE | TIM_DIER_CC1IE;
    TIM21->EGR = TIM_EGR_UG;
    TIM21->SR = 0;
    NVIC_SetPriority(TIM21_IRQn, (1U << __NVIC_PRIO_BITS) - 1U);
    NVIC_EnableIRQ(TIM21_IRQn);
    TIM21->CR1 = TIM_CR1_CEN;
}

void board_leds_off(void) {
    for (unsigned i = 0; i < 4; i++) s_colour[i] = 0;
    GPIOB->BRR = LED_PINS_ALL;
}

void board_leds_write(bool lit0, bool lit1, uint8_t host_leds) {
    (void)lit0;
    uint8_t c = eck_get_led_style(0); /* VIA: bit 0 red, 1 green, 2 blue */
    uint32_t colour = (c & 1U ? RED : 0U) | (c & 2U ? GREEN : 0U) | (c & 4U ? BLUE : 0U);
    TIM21->CCR1 = CCR1_OF(eck_get_led_style(1));
    for (unsigned i = 0; i < 3; i++) s_colour[i] = ((host_leds >> i) & 1U) ? colour : 0U;
    s_colour[MODE_SLOT] = lit1 ? colour : 0U;
}

void board_leds_notify(bool on) {
    for (unsigned i = 0; i < 3; i++) s_colour[i] = 0;
    s_colour[MODE_SLOT] = on ? NOTIFY_COLOUR : 0U;
}

/* Before ST's DFU loader: Mode LED lit magenta (red + blue) and held across the jump. */
void board_leds_dfu(void) {
    NVIC_DisableIRQ(TIM21_IRQn);
    TIM21->CR1 = 0;
    uint32_t on = LED_PWR_EN | k_select[MODE_SLOT] | RED | BLUE;
    GPIOB->BSRR = on | ((LED_PINS_ALL & ~on) << 16);
}
