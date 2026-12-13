/* Startup and vector table for the LKS32MC08x (Cortex-M0). */
#include <stdint.h>

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
extern int main(void);

/* Defined in board.c: forces motor PWM outputs off. Must be safe to call from any state. */
extern void board_outputs_off(void);

void Reset_Handler(void);
void Default_Handler(void);

void Reset_Handler(void)
{
    uint32_t *src = &_sidata;
    uint32_t *dst = &_sdata;
    while (dst < &_edata) {
        *dst++ = *src++;
    }
    for (dst = &_sbss; dst < &_ebss; ) {
        *dst++ = 0;
    }
    main();
    board_outputs_off();
    for (;;) {
    }
}

/* Any unexpected exception or interrupt: make the power stage safe, then hang.
 * (Once the watchdog is enabled, a hang here ends in a reset.) */
void Default_Handler(void)
{
    board_outputs_off();
    for (;;) {
    }
}

#define WEAK_ALIAS __attribute__((weak, alias("Default_Handler")))
void NMI_Handler(void) WEAK_ALIAS;
void HardFault_Handler(void) WEAK_ALIAS;
void SVC_Handler(void) WEAK_ALIAS;
void PendSV_Handler(void) WEAK_ALIAS;
void SysTick_Handler(void) WEAK_ALIAS;
void UTIMER0_IRQHandler(void) WEAK_ALIAS;
void UTIMER1_IRQHandler(void) WEAK_ALIAS;
void UTIMER2_IRQHandler(void) WEAK_ALIAS;
void UTIMER3_IRQHandler(void) WEAK_ALIAS;
void ENCODER0_IRQHandler(void) WEAK_ALIAS;
void ENCODER1_IRQHandler(void) WEAK_ALIAS;
void I2C0_IRQHandler(void) WEAK_ALIAS;
void GPIO_IRQHandler(void) WEAK_ALIAS;
void UART0_IRQHandler(void) WEAK_ALIAS;
void HALL_IRQHandler(void) WEAK_ALIAS;
void SPI0_IRQHandler(void) WEAK_ALIAS;
void ADC0_IRQHandler(void) WEAK_ALIAS;
void DSP_IRQHandler(void) WEAK_ALIAS;
void MCPWM_IRQHandler(void) WEAK_ALIAS;
void UART1_IRQHandler(void) WEAK_ALIAS;
void CMP_IRQHandler(void) WEAK_ALIAS;
void WAKE_IRQHandler(void) WEAK_ALIAS;
void PWRDN_IRQHandler(void) WEAK_ALIAS;
void DMA_IRQHandler(void) WEAK_ALIAS;
void CAN_IRQHandler(void) WEAK_ALIAS;
void SIF_IRQHandler(void) WEAK_ALIAS;

typedef void (*vector_t)(void);

__attribute__((section(".isr_vector"), used))
const vector_t vector_table[16 + 32] = {
    (vector_t)(uintptr_t)&_estack,
    Reset_Handler,
    NMI_Handler,
    HardFault_Handler,
    0, 0, 0, 0, 0, 0, 0,
    SVC_Handler,
    0, 0,
    PendSV_Handler,
    SysTick_Handler,
    /* IRQ 0..20 (numbering per LKS32MC08x SVD) */
    UTIMER0_IRQHandler,   /* 0  TIMER0 */
    UTIMER1_IRQHandler,   /* 1  TIMER1 */
    UTIMER2_IRQHandler,   /* 2  TIMER2 */
    UTIMER3_IRQHandler,   /* 3  TIMER3 */
    ENCODER0_IRQHandler,  /* 4 */
    ENCODER1_IRQHandler,  /* 5 */
    I2C0_IRQHandler,      /* 6 */
    GPIO_IRQHandler,      /* 7 */
    UART0_IRQHandler,     /* 8 */
    HALL_IRQHandler,      /* 9 */
    SPI0_IRQHandler,      /* 10 */
    ADC0_IRQHandler,      /* 11 */
    DSP_IRQHandler,       /* 12 */
    MCPWM_IRQHandler,     /* 13 */
    UART1_IRQHandler,     /* 14 */
    CMP_IRQHandler,       /* 15 */
    WAKE_IRQHandler,      /* 16 */
    PWRDN_IRQHandler,     /* 17 */
    DMA_IRQHandler,       /* 18 */
    CAN_IRQHandler,       /* 19 */
    SIF_IRQHandler,       /* 20 */
    Default_Handler, Default_Handler, Default_Handler, Default_Handler, Default_Handler,
    Default_Handler, Default_Handler, Default_Handler, Default_Handler, Default_Handler,
    Default_Handler,      /* 21..31 unused */
};
