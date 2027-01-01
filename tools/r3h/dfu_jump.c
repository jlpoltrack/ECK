/* Temporary Realforce R3 Hybrid (R3HD11) Bank 2 image: starts ST's USB DFU loader
 * (0483:df11) so the data EEPROM (0x08080000..0x080817FF), Bank 1 (Topre updater),
 * and Bank 2 can be backed up cleanly before flashing ECK (tools/r3h/r3h_backup.py).
 *
 * Anti-brick fallback: if RDP != Level 0 (0xAA) or the ST ROM entry does not match,
 * erases our own Bank 2 page 0 (0x08010000) and resets so Topre's Bank 1 sees an
 * invalid Bank 2 CRC and stays in its USB updater.
 */
#include <stdbool.h>
#include <stdint.h>

#define ROM_DFU_KEEP_IOP (1U << 1) /* keep GPIOB so Mode LED stays magenta in DFU */
#include "rom_dfu.h"
#include "stm32l0xx.h"

#define BANK2 0x08010000UL
#define RDP_LEVEL0 0xAAU

/* R3HD11 Mode LED (PB9 power rail + PB15 Mode select + PB2 Red + PB11 Blue = magenta). */
#define R3H_DFU_LED_PINS ((1U << 9) | (1U << 15) | (1U << 2) | (1U << 11))

static void light_mode_led_magenta(void) {
    RCC->IOPENR |= RCC_IOPENR_GPIOBEN;
    static const uint8_t pins[] = {2, 9, 10, 11, 12, 13, 14, 15};
    for (unsigned i = 0; i < sizeof(pins); i++) {
        uint32_t pin = pins[i];
        GPIOB->MODER = (GPIOB->MODER & ~(3U << (pin * 2))) | (1U << (pin * 2));
        GPIOB->OTYPER &= ~(1U << pin);
        GPIOB->PUPDR &= ~(3U << (pin * 2));
    }
    GPIOB->BRR = (1U << 10) | (1U << 12) | (1U << 13) | (1U << 14);
    GPIOB->BSRR = R3H_DFU_LED_PINS;
}

/* Fallback (protected chip or unknown ROM): erase our vector page so Topre's Bank 1
 * finds a CRC mismatch in Bank 2 and stays in its updater. Runs from page 1 on. */
static void __attribute__((noreturn)) give_back_to_updater(void) {
    __disable_irq();
    while (FLASH->SR & FLASH_SR_BSY) {}
    if (FLASH->PECR & FLASH_PECR_PELOCK) {
        FLASH->PEKEYR = 0x89ABCDEFUL;
        FLASH->PEKEYR = 0x02030405UL;
    }
    if (FLASH->PECR & FLASH_PECR_PRGLOCK) {
        FLASH->PRGKEYR = 0x8C9DAEBFUL;
        FLASH->PRGKEYR = 0x13141516UL;
    }
    FLASH->PECR |= FLASH_PECR_ERASE | FLASH_PECR_PROG;
    *(volatile uint32_t *)BANK2 = 0;
    while (FLASH->SR & FLASH_SR_BSY) {}
    FLASH->PECR &= ~(FLASH_PECR_ERASE | FLASH_PECR_PROG);
    FLASH->PECR |= FLASH_PECR_PELOCK;
    NVIC_SystemReset();
    for (;;) {}
}

void __attribute__((noreturn)) Reset_Handler(void) {
    /* ST's loader refuses reads and writes on a protected chip: never enter it then. */
    if ((FLASH->OPTR & FLASH_OPTR_RDPROT) == RDP_LEVEL0) {
        light_mode_led_magenta();
        (void)rom_dfu_enter();
    }
    give_back_to_updater();
}

/* Vectors alone in page 0 (128 B), code from page 1: the fallback erases page 0 only. */
__attribute__((section(".isr_vector"), used)) static const uintptr_t vectors[32] = {
    0x20004000UL,
    (uintptr_t)Reset_Handler,
    (uintptr_t)give_back_to_updater,
    (uintptr_t)give_back_to_updater,
};
