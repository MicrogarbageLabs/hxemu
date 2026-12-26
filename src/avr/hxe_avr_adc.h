/* hxe_avr_adc.h -- the megaAVR's 10-bit successive-approximation ADC (ADMUX,
 * ADCSRA, ADCSRB, ADCL/ADCH, DIDR0).
 *
 * Timing as the datasheet gives it, in ADC clocks (the CPU clock over ADPS's
 * divider, counted from when ADEN was set): a conversion starts at the next ADC
 * clock edge after ADSC is written, samples the input 1.5 clocks in and
 * finishes 13 clocks in. The first one after enabling takes 25 and samples at
 * 13.5. An auto-triggered conversion starts at its trigger, samples 2 clocks in
 * and finishes 13.5 in; free running starts the next as each finishes.
 *
 * The result is Vin * 1024 / Vref, clamped to 0..1023. Vref is AVcc, the
 * internal 1.1 V, or what's on AREF. Each channel's voltage comes from, in
 * order: a source function a device model set (a thermistor, a potentiometer,
 * a waveform), a fixed voltage, or the pin's digital level times AVcc. Channel
 * 8 is the temperature sensor, 14 the 1.1 V bandgap, 15 ground.
 *
 * ADCL is read first: reading it holds ADCL and ADCH until ADCH is read, and a
 * conversion that finishes meanwhile is lost, as on the chip. Auto trigger
 * sources: free running, INT0, Timer0 compare A and overflow, Timer1 compare B,
 * overflow and capture, each on its flag's rising edge (so a flag left set
 * triggers nothing). The analog comparator source and the noise-reduction
 * sleep mode's auto start aren't modelled yet. */
#ifndef HXE_AVR_ADC_H
#define HXE_AVR_ADC_H

#include "hxe_avr.h"
#include "core/hxe_net.h"

typedef double (*hxe_analog_fn)(void *ctx, hxe_time t);   /* volts at time t */

typedef struct hxe_avr_adc {
    hxe_avr   *cpu;
    hxe_sched *sched;
    hxe_event  ev;
    int        vec;
    const hxe_net *pin[8];          /* ADC0-7's pins, for the digital fallback (NULL: none) */
    struct { hxe_analog_fn fn; void *ctx; double volts; bool fixed; } in[8];
    double     avcc, aref, temp_c;  /* the board: AVcc, what's on AREF (0: nothing), the die's temperature */

    uint8_t    admux, adcsra, adcsrb, didr0;
    uint16_t   result;
    uint8_t    adch_held;           /* ADCH as held by an ADCL read */
    bool       held;
    hxe_time   enabled_at;          /* when ADEN was set: the ADC clock's phase */
    bool       first;               /* the next conversion is the first after enabling */
    enum { ADC_IDLE, ADC_SAMPLE, ADC_FINISH } phase;
    int        channel;             /* latched at the conversion's start */
    uint8_t    refs;
    uint16_t   sampled;
    hxe_time   end;                 /* the conversion's end */
    bool       aref_reported, trig_reported;
} hxe_avr_adc;

/* registers from adcl: ADCL, ADCH, ADCSRA, ADCSRB, ADMUX, (reserved), DIDR0 */
void hxe_avr_adc_init(hxe_avr_adc *a, hxe_avr *cpu, hxe_space *data, uint16_t adcl, int vec,
                      const hxe_net *pins[8]);
void hxe_avr_adc_ack(hxe_avr_adc *a, int vec);
void hxe_avr_adc_reset(hxe_avr_adc *a);          /* registers only: the board's inputs stay */
void hxe_avr_adc_set_volts(hxe_avr_adc *a, int ch, double volts);
void hxe_avr_adc_set_source(hxe_avr_adc *a, int ch, hxe_analog_fn fn, void *ctx);
/* auto trigger sources (ADCSRB.ADTS): 2 INT0, 3 Timer0 compare A, 4 Timer0
 * overflow, 5 Timer1 compare B, 6 Timer1 overflow, 7 Timer1 capture */
void hxe_avr_adc_trigger(hxe_avr_adc *a, int source, hxe_time when);
/* the voltage a channel reads now (the debugger's view) */
double hxe_avr_adc_volts(const hxe_avr_adc *a, int ch, hxe_time t);

#endif
