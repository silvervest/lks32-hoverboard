#include "adc.h"

#include "lks32mc08x.h"

#define ADC_IF_EOS0 (1u << 0)

/* Channel select per slot: each CHNx register holds two 8-bit channel numbers
 * (low byte = even slot, high byte = odd slot). */
#define CHPAIR(lo, hi) ((uint32_t)(lo) | ((uint32_t)(hi) << 8))

void adc_init(void)
{
    SYS_WR_PROTECT = 0x7A83;
    SYS_AFE_REG0 = 0;        /* OPA feedback 200k : 10.2k (+ external R0) on all amps */
    SYS_AFE_REG1 = 1u << 3;  /* GAIN_REF = 1 (1.2 V ref, recommended at 3.3 V); DAC 3 V range */
    SYS_WR_PROTECT = 0;

    ADC0_IE = 0;
    ADC0_IF = 0xFF;
    ADC0_CFG = 0;            /* left aligned */
    ADC0_TRIG = 0;           /* triggers off while configuring */
    ADC0_CHNT0 = ADC_NUM_SLOTS;
    ADC0_GAIN0 = 0;          /* gain 1/3 on every slot */
    ADC0_GAIN1 = 0;

    ADC0_CHN0 = CHPAIR(1, 3);    /* IA, IB (first: closest to the valley) */
    ADC0_CHN1 = CHPAIR(0, 17);   /* IBUS, VBAT   */
    ADC0_CHN2 = CHPAIR(4, 9);    /* BUTTON, CHG  */
    ADC0_CHN3 = CHPAIR(18, 19);  /* TEMP, VSS    */
    ADC0_CHN4 = CHPAIR(7, 12);   /* P0.3, P2.9   */

    /* Analog pins need nothing else: board_init() leaves every pin with input and
     * output buffers disabled (PIE=POE=0, AF0) except the ones it explicitly uses. */

    ADC0_TRIG = 1u << 2;     /* MCPWM TMR2 trigger, single segment (stock TRIG=4) */
}

int adc_scan(int16_t out[ADC_NUM_SLOTS])
{
    /* DATn are 16-bit results at 4-byte spacing from ADC0_BASE. */
    volatile uint32_t *dat = (volatile uint32_t *)ADC0_BASE;
    int fresh = (ADC0_IF & ADC_IF_EOS0) != 0;

    ADC0_IF = ADC_IF_EOS0;
    for (int s = 0; s < ADC_NUM_SLOTS; s++) {
        out[s] = (int16_t)((int16_t)(dat[s] & 0xFFFFu) >> 4);
    }
    return fresh ? 0 : 1;
}
