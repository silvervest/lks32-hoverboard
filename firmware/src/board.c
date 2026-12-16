/* Board support: clocks, pins, interrupt-driven UART0, SysTick millisecond counter. */
#include "board.h"

#include "lks32mc08x.h"
#include "lks32mc08x_gpio.h"
#include "lks32mc08x_uart.h"

#define MCPWM_MOE (1u << 6)
#define UART_STT_TX_EMPTY (1u << 0)
#define UART_IF_RX_DONE   (1u << 1)
#define UART_IF_TX_EMPTY  (1u << 2) /* transmit buffer empty */

/* Pins held high through the peripheral reset: the latch, on the master only. */
#if BOARD_ROLE_SLAVE
#define GPIO3_KEEP_HIGH 0u
#else
#define GPIO3_KEEP_HIGH LATCH_PIN
#endif

static volatile uint32_t s_millis;

void SysTick_Handler(void)
{
    s_millis++;
}

uint32_t board_millis(void)
{
    return s_millis;
}

static void delay_cycles(uint32_t n)
{
    for (volatile uint32_t i = 0; i < n; i++) {
        __NOP();
    }
}

/* Safe from any context (also called from fault handlers): clear the MCPWM master
 * output enable so all six gate outputs return to their default (low) level, and
 * make sure the PWM pins are plain GPIO outputs driven low. */
void board_outputs_off(void)
{
    MCPWM_PRT = 0xDEAD;
    MCPWM_FAIL &= ~MCPWM_MOE;
    MCPWM_PRT = 0xCAFE;
    GPIO1_PDO &= ~(uint32_t)PWM_PINS;
}

static void pins_out(GPIO_TypeDef *port, uint32_t pins)
{
    GPIO_InitTypeDef g;
    GPIO_StructInit(&g);
    g.GPIO_Pin = pins;
    g.GPIO_Mode = GPIO_Mode_OUT;
    GPIO_Init(port, &g);
}

/* A core/system reset on this part does NOT reset peripheral or GPIO registers
 * (observed: after SYSRESETREQ the previous program's MCPWM config, AF3 on the PWM
 * pins and stray GPIO outputs were all still live). So put every peripheral and
 * every pin into a known state explicitly, keeping the power latch (P3.2) high
 * throughout on the master so it doesn't drop its own supply.
 * The analog/PLL registers are left to clocks_init(): clearing SYS_AFE_REG5 while
 * running from the PLL would stop the clock. */
static void gpio_port_reset(volatile uint32_t *base, uint32_t keep_out_high)
{
    /* Offsets (bytes): PIE 0x00, POE 0x04, PDO 0x0C, PUE 0x10, PODE 0x18,
     * F3210 0x20, F7654 0x24, FBA98 0x28, FFEDC 0x2C. */
    base[0x0C / 4] = keep_out_high;            /* PDO: only kept pins high */
    base[0x04 / 4] = keep_out_high;            /* POE: only kept pins driven */
    base[0x00 / 4] = 0;                        /* PIE */
    base[0x10 / 4] = 0;                        /* PUE */
    base[0x18 / 4] = 0;                        /* PODE */
    base[0x20 / 4] = 0;                        /* AF0 (GPIO) on every pin */
    base[0x24 / 4] = 0;
    base[0x28 / 4] = 0;
    base[0x2C / 4] = 0;
}

static void peripherals_reset(void)
{
    SYS_WR_PROTECT = 0x7A83;
    SYS_SFT_RST = 0xFFF; /* assert reset on all peripheral modules (incl. MCPWM, UART, ADC) */
    SYS_SFT_RST = 0;     /* release */
    SYS_WR_PROTECT = 0;

    gpio_port_reset((volatile uint32_t *)GPIO0_BASE, 0);
    gpio_port_reset((volatile uint32_t *)GPIO1_BASE, 0);
    gpio_port_reset((volatile uint32_t *)GPIO2_BASE, 0);
    gpio_port_reset((volatile uint32_t *)GPIO3_BASE, GPIO3_KEEP_HIGH);
}

static void clocks_init(void)
{
    SYS_WR_PROTECT = 0x7A83;
    /* Analog power-up: PLL, ADC, OPA0/1/3, CMP0, DAC, temperature sensor.
     * (CMP1 for the hardware over-current trip comes later, F5.) */
    SYS_AFE_REG5 = 0xB06F;
    delay_cycles(1000); /* PLL settle; datasheet says 6 us, we're on the 4 MHz RC */
    SYS_CLK_CFG = 0x1FF; /* PLL, full-speed divider -> 96 MHz */
    SYS_CLK_DIV2 = 0;    /* UART clock = MCLK */
    SYS_CLK_FEN = 0x1FF; /* all peripheral clocks */
    FLASH_CFG |= 0x00080000u; /* prefetch */
    SYS_WR_PROTECT = 0;
}

static void uart_init(void)
{
    GPIO_InitTypeDef g;

    GPIO_StructInit(&g);
    g.GPIO_Pin = UART_TX_PIN;
    g.GPIO_Mode = GPIO_Mode_OUT;
    GPIO_Init(UART_TX_PORT, &g);
    GPIO_PinAFConfig(UART_TX_PORT, UART_TX_SRC, AF4_UART);

    GPIO_StructInit(&g);
    g.GPIO_Pin = UART_RX_PIN;
    g.GPIO_Mode = GPIO_Mode_IN;
    g.GPIO_PuPd = GPIO_PuPd_UP;
    GPIO_Init(UART_RX_PORT, &g);
    GPIO_PinAFConfig(UART_RX_PORT, UART_RX_SRC, AF4_UART);

    UART_InitTypeDef u;
    UART_StructInit(&u);
    u.BaudRate = UART_BAUD;
    u.WordLength = UART_WORDLENGTH_8b;
    u.StopBits = UART_STOPBITS_1b;
    u.FirstSend = UART_FIRSTSEND_LSB;
    u.ParityMode = UART_Parity_NO;
    u.IRQEna = UART_IRQEna_RcvOver; /* TX-empty is enabled only while sending */
    UART_Init(UART0, &u);
    UART0_IF = 0xFF;

    /* Below the motor ISR (priority 0), which must never wait. */
    NVIC_SetPriority(UART0_IRQn, 1);
    NVIC_EnableIRQ(UART0_IRQn);
}

void board_init(void)
{
    __disable_irq();

    /* Power stage safe before anything else. */
    board_outputs_off();

#if !BOARD_ROLE_SLAVE
    /* Hold the power latch as early as possible. */
    GPIO3_PDO |= LATCH_PIN;
    GPIO3_POE |= LATCH_PIN;
#endif

    /* Don't trust reset values: a soft/watchdog reset leaves peripherals configured. */
    peripherals_reset();

    clocks_init();

    /* PWM pins: plain GPIO outputs, driven low (both FETs of every phase off). */
    GPIO1_PDO &= ~(uint32_t)PWM_PINS;
    pins_out(PWM_PORT, PWM_PINS);

    /* Halls: inputs, no internal pull (the board appears to have external pull-ups). */
    GPIO_InitTypeDef g;
    GPIO_StructInit(&g);
    g.GPIO_Pin = HALL_PINS;
    g.GPIO_Mode = GPIO_Mode_IN;
    GPIO_Init(HALL_PORT, &g);

#if BOARD_ROLE_SLAVE
    /* Supply supervisor output: digital input with pull-up. */
    GPIO_StructInit(&g);
    g.GPIO_Pin = SUPPLY_FAULT_PIN;
    g.GPIO_Mode = GPIO_Mode_IN;
    g.GPIO_PuPd = GPIO_PuPd_UP;
    GPIO_Init(GPIO0, &g);
#endif

    /* LED group 1. */
    pins_out(GPIO0, LED_P0_PINS);
    pins_out(GPIO2, LED_P2_PINS);
    pins_out(GPIO3, LED_P3_PINS);
    board_leds(0);

    uart_init();

    SysTick_Config(BOARD_MCLK_HZ / 1000u);
    __enable_irq();
}

void board_leds(int on)
{
    if (on) {
        GPIO_SetBits(GPIO0, LED_P0_PINS);
        GPIO_SetBits(GPIO2, LED_P2_PINS);
        GPIO_SetBits(GPIO3, LED_P3_PINS);
    } else {
        GPIO_ResetBits(GPIO0, LED_P0_PINS);
        GPIO_ResetBits(GPIO2, LED_P2_PINS);
        GPIO_ResetBits(GPIO3, LED_P3_PINS);
    }
}

uint32_t board_hall(void)
{
    return (GPIO2_PDI >> HALL_SHIFT) & 7u;
}

int board_supply_fault(void)
{
#if BOARD_ROLE_SLAVE
    return (GPIO0_PDI & SUPPLY_FAULT_PIN) ? 1 : 0;
#else
    return 0;
#endif
}

/* ---- UART0: ring buffers filled/drained by the interrupt ----
 * Single producer / single consumer per ring: indices are free-running and only
 * written by one side each, so no locking is needed except to start a transmission. */
#define UART_RX_SIZE 256u /* powers of two */
#define UART_TX_SIZE 256u

static volatile uint8_t s_rx[UART_RX_SIZE];
static volatile uint32_t s_rx_head, s_rx_tail; /* head: ISR, tail: main */
static volatile uint32_t s_rx_overruns;
static volatile uint8_t s_tx[UART_TX_SIZE];
static volatile uint32_t s_tx_head, s_tx_tail; /* head: main, tail: ISR */
static volatile uint8_t s_tx_busy;            /* TX-empty interrupt enabled */

void UART0_IRQHandler(void)
{
    uint32_t f = UART0_IF;

    if (f & UART_IF_RX_DONE) {
        UART0_IF = UART_IF_RX_DONE;
        uint8_t b = (uint8_t)(UART0_BUFF & 0xFFu);
        uint32_t h = s_rx_head;
        if (h - s_rx_tail < UART_RX_SIZE) {
            s_rx[h % UART_RX_SIZE] = b;
            s_rx_head = h + 1u;
        } else {
            s_rx_overruns++;
        }
    }
    if ((f & UART_IF_TX_EMPTY) && s_tx_busy) {
        UART0_IF = UART_IF_TX_EMPTY;
        uint32_t t = s_tx_tail;
        if (t != s_tx_head) {
            UART0_BUFF = s_tx[t % UART_TX_SIZE];
            s_tx_tail = t + 1u;
        } else {
            UART0_IE &= ~UART_IRQEna_SendBuffEmpty;
            s_tx_busy = 0;
        }
    }
}

int uart_getc(void)
{
    uint32_t t = s_rx_tail;
    if (t == s_rx_head) {
        return -1;
    }
    int c = s_rx[t % UART_RX_SIZE];
    s_rx_tail = t + 1u;
    return c;
}

int uart_write(const uint8_t *p, uint32_t n)
{
    uint32_t h = s_tx_head;
    if (UART_TX_SIZE - (h - s_tx_tail) < n) {
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) {
        s_tx[(h + i) % UART_TX_SIZE] = p[i];
    }
    s_tx_head = h + n;

    /* Mask only the UART interrupt: the motor ISR must never be held off. */
    NVIC_DisableIRQ(UART0_IRQn);
    if (!s_tx_busy) {
        s_tx_busy = 1;
        if (UART0_STT & UART_STT_TX_EMPTY) {
            /* idle: send the first byte by hand; its TX-empty interrupt sends the rest */
            uint32_t t = s_tx_tail;
            UART0_IF = UART_IF_TX_EMPTY;
            UART0_BUFF = s_tx[t % UART_TX_SIZE];
            s_tx_tail = t + 1u;
        }
        /* otherwise the byte still in the buffer raises TX-empty when it moves out */
        UART0_IE |= UART_IRQEna_SendBuffEmpty;
    }
    NVIC_EnableIRQ(UART0_IRQn);
    return 0;
}

uint32_t uart_rx_overruns(void)
{
    return s_rx_overruns;
}
