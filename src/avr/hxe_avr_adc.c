/* hxe_avr_adc.c -- ATmega48/88/168/328 datasheet, chapter 24 (Analog-to-
 * Digital Converter). */
#include "hxe_avr_adc.h"
#include "core/hxe_log.h"

enum { R_ADCL, R_ADCH, R_ADCSRA, R_ADCSRB, R_ADMUX, R_DIDR0 = 6 };
/* ADCSRA */
enum { ADEN = 0x80, ADSC = 0x40, ADATE = 0x20, ADIF = 0x10, ADIE = 0x08 };
/* ADMUX */
enum { ADLAR = 0x20 };

static const uint8_t divider[8] = { 2, 2, 4, 8, 16, 32, 64, 128 };

static hxe_time adc_clock(const hxe_avr_adc *a) { return a->cpu->period * divider[a->adcsra & 7]; }

static void irqs(hxe_avr_adc *a) {
    hxe_avr_irq(a->cpu, a->vec, (a->adcsra & ADIF) && (a->adcsra & ADIE));
}

double hxe_avr_adc_volts(const hxe_avr_adc *a, int ch, hxe_time t) {
    if (ch < 8) {
        if (a->in[ch].fn) return a->in[ch].fn(a->in[ch].ctx, t);
        if (a->in[ch].fixed) return a->in[ch].volts;
        return a->pin[ch] && hxe_net_bit(a->pin[ch]) ? a->avcc : 0.0;
    }
    if (ch == 8) return 0.314 + (a->temp_c - 25.0) * 0.00103;  /* the datasheet's table: 242 mV at -45 C, 314 at 25, 380 at 85 */
    if (ch == 14) return 1.1;
    return 0.0;                                                 /* 15: GND; 9-13 reserved */
}

static uint16_t convert(hxe_avr_adc *a, hxe_time t) {
    double vref = a->refs == 3 ? 1.1 : a->refs == 1 ? a->avcc : a->aref;
    if (a->refs == 2) vref = a->avcc;                           /* reserved: reads as AVcc */
    if (vref <= 0.0) {
        if (!a->aref_reported) {
            hxe_log(HXE_WARN, "ADC: the reference is AREF and nothing is on AREF; conversions read 1023");
            a->aref_reported = true;
        }
        return 1023;
    }
    double v = hxe_avr_adc_volts(a, a->channel, t);
    double code = v * 1024.0 / vref;
    if (code <= 0.0) return 0;
    if (code >= 1023.0) return 1023;
    return (uint16_t)code;
}

/* a conversion starts at t; sample and end are in half ADC clocks from t */
static void start(hxe_avr_adc *a, hxe_time t, unsigned sample_half, unsigned end_half) {
    hxe_time clk = adc_clock(a);
    a->channel = a->admux & 0x0F;
    a->refs = a->admux >> 6;
    a->end = t + clk * end_half / 2;
    a->phase = ADC_SAMPLE;
    a->first = false;
    a->adcsra |= ADSC;
    hxe_sched_at(a->sched, &a->ev, t + clk * sample_half / 2);
}

/* ADSC written: the next ADC clock edge */
static void start_manual(hxe_avr_adc *a) {
    hxe_time now = hxe_sched_now(a->sched), clk = adc_clock(a);
    hxe_time since = now - a->enabled_at;
    hxe_time t = a->enabled_at + (since + clk - 1) / clk * clk;
    if (a->first) start(a, t, 27, 50);                          /* 13.5 and 25 clocks */
    else start(a, t, 3, 26);                                    /* 1.5 and 13 */
}

static void on_event(void *ctx, hxe_time when) {
    hxe_avr_adc *a = ctx;
    if (a->phase == ADC_SAMPLE) {
        a->sampled = convert(a, when);
        a->phase = ADC_FINISH;
        hxe_sched_at(a->sched, &a->ev, a->end);
        return;
    }
    a->phase = ADC_IDLE;
    if (!a->held) a->result = a->sampled;                       /* held by an ADCL read: this one is lost */
    a->adcsra |= ADIF;
    a->adcsra &= (uint8_t)~ADSC;
    irqs(a);
    if ((a->adcsra & ADATE) && (a->adcsrb & 7) == 0) start(a, when, 3, 26);   /* free running */
}

void hxe_avr_adc_trigger(hxe_avr_adc *a, int source, hxe_time when) {
    if (!(a->adcsra & ADEN) || !(a->adcsra & ADATE) || (a->adcsrb & 7) != source) return;
    if (a->phase != ADC_IDLE) return;                           /* a trigger during a conversion is ignored */
    if (a->first) start(a, when, 27, 50);
    else start(a, when, 4, 27);                                 /* 2 and 13.5 */
}

static uint8_t adc_read(void *dev, unsigned reg, const hxe_access *acc) {
    hxe_avr_adc *a = dev;
    uint16_t r = (a->admux & ADLAR) ? (uint16_t)(a->result << 6) : a->result;
    switch (reg) {
    case R_ADCL:
        if (!acc->debug) { a->held = true; a->adch_held = (uint8_t)(r >> 8); }
        return (uint8_t)r;
    case R_ADCH:
        if (a->held) {
            uint8_t v = a->adch_held;
            if (!acc->debug) a->held = false;
            return v;
        }
        return (uint8_t)(r >> 8);
    case R_ADCSRA: return a->adcsra;
    case R_ADCSRB: return a->adcsrb;
    case R_ADMUX:  return a->admux;
    default:       return a->didr0;
    }
}

static void adc_write(void *dev, unsigned reg, uint8_t v, const hxe_access *acc) {
    hxe_avr_adc *a = dev;
    (void)acc;
    switch (reg) {
    case R_ADCSRA: {
        bool was_on = a->adcsra & ADEN;
        uint8_t keep = a->adcsra & (ADSC | ADIF);
        if (v & ADIF) keep &= (uint8_t)~ADIF;                   /* write 1 to clear */
        a->adcsra = (uint8_t)((v & ~(ADSC | ADIF)) | keep);
        if (!(v & ADEN)) {                                      /* off: any conversion stops */
            hxe_sched_cancel(a->sched, &a->ev);
            a->phase = ADC_IDLE;
            a->adcsra &= (uint8_t)~ADSC;
        } else if (!was_on) {
            a->enabled_at = hxe_sched_now(a->sched);
            a->first = true;
        }
        if ((v & ADEN) && (v & ADSC) && a->phase == ADC_IDLE) start_manual(a);
        break;
    }
    case R_ADCSRB:
        a->adcsrb = v & 0x47;
        if ((v & 7) == 1 && !a->trig_reported) {
            hxe_log(HXE_WARN, "ADC: the analog comparator auto trigger isn't modelled yet");
            a->trig_reported = true;
        }
        break;
    case R_ADMUX: a->admux = v & 0xEF; break;
    case R_DIDR0: a->didr0 = v & 0x3F; break;
    default: break;                                             /* ADCL, ADCH: read only */
    }
    irqs(a);
}

void hxe_avr_adc_ack(hxe_avr_adc *a, int vec) {
    if (vec == a->vec) { a->adcsra &= (uint8_t)~ADIF; irqs(a); }
}

void hxe_avr_adc_set_volts(hxe_avr_adc *a, int ch, double volts) {
    if (ch < 0 || ch > 7) return;
    a->in[ch].volts = volts;
    a->in[ch].fixed = true;
}

void hxe_avr_adc_set_source(hxe_avr_adc *a, int ch, hxe_analog_fn fn, void *ctx) {
    if (ch < 0 || ch > 7) return;
    a->in[ch].fn = fn;
    a->in[ch].ctx = ctx;
}

void hxe_avr_adc_init(hxe_avr_adc *a, hxe_avr *cpu, hxe_space *data, uint16_t adcl, int vec,
                      const hxe_net *pins[8]) {
    *a = (hxe_avr_adc){ .cpu = cpu, .sched = cpu->sched, .vec = vec, .avcc = 5.0, .temp_c = 25.0 };
    for (int i = 0; i < 8; i++) a->pin[i] = pins ? pins[i] : NULL;
    hxe_event_init(&a->ev, on_event, a);
    hxe_space_map_io(data, adcl + R_ADCL,   "ADCL",   adc_read, adc_write, a, R_ADCL);
    hxe_space_map_io(data, adcl + R_ADCH,   "ADCH",   adc_read, adc_write, a, R_ADCH);
    hxe_space_map_io(data, adcl + R_ADCSRA, "ADCSRA", adc_read, adc_write, a, R_ADCSRA);
    hxe_space_map_io(data, adcl + R_ADCSRB, "ADCSRB", adc_read, adc_write, a, R_ADCSRB);
    hxe_space_map_io(data, adcl + R_ADMUX,  "ADMUX",  adc_read, adc_write, a, R_ADMUX);
    hxe_space_map_io(data, adcl + R_DIDR0,  "DIDR0",  adc_read, adc_write, a, R_DIDR0);
}

void hxe_avr_adc_reset(hxe_avr_adc *a) {
    hxe_sched_cancel(a->sched, &a->ev);
    a->admux = a->adcsra = a->adcsrb = a->didr0 = 0;
    a->result = 0;
    a->held = false;
    a->phase = ADC_IDLE;
    irqs(a);
}
