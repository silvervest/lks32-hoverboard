/* ADC scan of all board analog inputs, triggered by MCPWM TMR2 once per PWM period
 * at counter -2976 (just after the valley, all low sides on), as the stock firmware
 * does (FINDINGS 2.1/5). The phase-current amps (low-side FET drop) are only valid
 * there, so they come first in the sequence. Left-aligned 16-bit results
 * (>>4 = 12-bit signed counts), gain 1/3 with GAIN_REF=1 -> +-3.6 V full scale,
 * 1.758 mV/count, no factory trims loaded.
 * Note: IBUS sampled at the valley is ~0 (no high side conducts there); it's kept
 * for offset/diagnostics only. Real bus-current sampling comes in F5. */
#ifndef ADC_H
#define ADC_H

#include <stdint.h>

enum adc_slot {
    ADC_IA = 0,     /* CH1   OPA1  phase A low-side FET drop   */
    ADC_IB,         /* CH3   OPA3  phase B low-side FET drop   */
    ADC_IBUS,       /* CH0   OPA0  bus shunt (4 mOhm, ~34 c/A) */
    ADC_VBAT,       /* CH17  P0.13 battery divider            */
    ADC_BUTTON,     /* CH4   P0.0  power button sense          */
    ADC_CHARGER,    /* CH9   P0.5  charger detect              */
    ADC_TEMP,       /* CH18  internal temperature sensor       */
    ADC_VSS,        /* CH19  internal ground reference         */
    ADC_SPARE_P03,  /* CH7   P0.3  (unused by stock)           */
    ADC_SPARE_P29,  /* CH12  P2.9  (unused by stock)           */
    ADC_NUM_SLOTS
};

/* Call after the MCPWM is running (motor_init), which provides the trigger. */
void adc_init(void);
/* Copy the most recent completed scan. Returns 0 if a new scan completed since the
 * last call, nonzero if not (the stale data is still copied). */
int adc_scan(int16_t out[ADC_NUM_SLOTS]);

#endif
