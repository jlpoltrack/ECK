#include "keyboard.h"
#include "platform.h"
#include "matrix_scan.h"
#include "board_init.h"
#if defined(ECK_BOARD_R3S) || defined(ECK_BOARD_R3H)
#include "board.h"
#include "board_config.h" /* ROM_DFU_KEEP_IOP */
#include "rom_dfu.h"
#endif
#include "stm32l0xx.h"
#include "tusb.h"
#include <string.h>

void USB_IRQHandler(void) {
    tud_int_handler(0);
}

void platform_init(void) {
    // 0. Board start-up: HHKB DIP switch check (and the Classic LED blink)
    board_early_init();

    // Configure system clocks for STM32L072: HSI16 + PLL -> 32MHz SYSCLK, HSI48 for USB
    // Enable HSI16 and HSI48
    RCC->CR |= RCC_CR_HSION;
    while (!(RCC->CR & RCC_CR_HSIRDY));

    // Bank 1 may leave PLL and bus prescalers configured. Switch away from
    // PLL before changing it and establish the frequencies expected by RTOS.
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_HSI;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI);
    RCC->CR &= ~RCC_CR_PLLON;
    while (RCC->CR & RCC_CR_PLLRDY);
    RCC->CR &= ~RCC_CR_HSIDIVEN;
    while (RCC->CR & RCC_CR_HSIDIVF);
    RCC->CFGR &= ~(RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2);

    // Enable HSI48 for crystal-less USB 2.0 Full Speed. HSI48 needs the VREFINT
    // buffer (as in ST's __HAL_RCC_HSI48_ENABLE); the Hybrid's Bank 1 does not leave it on.
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    SYSCFG->CFGR3 |= SYSCFG_CFGR3_ENREF_HSI48;
    RCC->CRRCR |= RCC_CRRCR_HSI48ON;
    while (!(RCC->CRRCR & RCC_CRRCR_HSI48RDY));

    RCC->CCIPR |= RCC_CCIPR_HSI48SEL;
    RCC->APB1ENR |= RCC_APB1ENR_CRSEN | RCC_APB1ENR_USBEN;
    // 48 MHz / 1 kHz SOF - 1; use the ST default error limit and trim.
    CRS->CR = 32U << CRS_CR_TRIM_Pos;
    CRS->CFGR = (47999U << CRS_CFGR_RELOAD_Pos) |
                (34U << CRS_CFGR_FELIM_Pos) | CRS_CFGR_SYNCSRC_1;
    CRS->CR |= CRS_CR_AUTOTRIMEN | CRS_CR_CEN;
    NVIC_SetPriority(USB_IRQn, 2);

    // Enable Power Control clock & configure Voltage Scaling Range 1 (1.8V) for 32MHz
    RCC->APB1ENR |= RCC_APB1ENR_PWREN;
    PWR->CR = (PWR->CR & ~PWR_CR_VOS) | PWR_CR_VOS_0; // Range 1
    while (PWR->CSR & PWR_CSR_VOSF);

    // Flash latency: 1 wait state for 32MHz Range 1
    FLASH->ACR |= FLASH_ACR_LATENCY;
    while (!(FLASH->ACR & FLASH_ACR_LATENCY));
    FLASH->ACR |= FLASH_ACR_PRFTEN; // prefetch: flash code (ISRs, tasks) runs closer to 0 WS speed

    // PLL configuration: HSI16 (16MHz) * 4 / 2 = 32MHz
    RCC->CFGR &= ~(RCC_CFGR_PLLSRC | RCC_CFGR_PLLMUL | RCC_CFGR_PLLDIV);
    RCC->CFGR |= (RCC_CFGR_PLLMUL4 | RCC_CFGR_PLLDIV2); // 16 * 4 / 2 = 32 MHz
    RCC->CR |= RCC_CR_PLLON;
    while (!(RCC->CR & RCC_CR_PLLRDY));

    // Select PLL as system clock source
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL);

    SystemCoreClock = 32000000;

    // Initialize HHKB matrix hardware (ADC, OpAmp, demuxers)
    eck_matrix_hardware_init();
}

void platform_system_reset(void) {
    __disable_irq();
    NVIC_SystemReset();
}

void HardFault_Handler(void) {
    platform_system_reset();
}

__attribute__((section(".RamFunc"), noinline))
void platform_bootloader_jump(void) {
#ifdef HHKB_HYBRID
    if (board_bootloader_jump()) return;
#endif
#if defined(ECK_BOARD_R3S) || defined(ECK_BOARD_R3H)
    board_leds_dfu();
    (void)rom_dfu_enter(); /* ST's USB DFU loader; returns only on an unknown ROM */
#endif
    __disable_irq();
    NVIC_SystemReset();
    while (1) { __NOP(); }
}
