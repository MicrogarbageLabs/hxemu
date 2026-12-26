/* hxe_avr_twi.c -- ATmega48/88/168/328 datasheet, chapter 21 (2-wire Serial
 * Interface), master transmitter and receiver modes. */
#include "hxe_avr_twi.h"
#include "core/hxe_log.h"

enum { R_TWBR, R_TWSR, R_TWAR, R_TWDR, R_TWCR, R_TWAMR };
/* TWCR */
enum { TWINT = 0x80, TWEA = 0x40, TWSTA = 0x20, TWSTO = 0x10, TWWC = 0x08, TWEN = 0x04, TWIE = 0x01 };
/* status codes (TWSR & 0xF8) */
enum { ST_START = 0x08, ST_RSTART = 0x10, ST_SLAW_ACK = 0x18, ST_SLAW_NACK = 0x20, ST_DATA_ACK = 0x28,
       ST_DATA_NACK = 0x30, ST_SLAR_ACK = 0x40, ST_SLAR_NACK = 0x48, ST_RDATA_ACK = 0x50,
       ST_RDATA_NACK = 0x58, ST_NONE = 0xF8 };

hxe_time hxe_avr_twi_scl_period(const hxe_avr_twi *w) {
    unsigned ps = 1u << (2 * (w->twsr & 3));
    return w->cpu->period * (16u + 2u * w->twbr * ps);
}

static void irqs(hxe_avr_twi *w) {
    hxe_avr_irq(w->cpu, w->vec, (w->twcr & TWINT) && (w->twcr & TWIE) && (w->twcr & TWEN));
}

static void set_status(hxe_avr_twi *w, uint8_t st) { w->twsr = (uint8_t)((w->twsr & 3) | st); }

static void after(hxe_avr_twi *w, unsigned scl_periods, uint8_t status) {
    w->busy = true;
    w->next_status = status;
    hxe_sched_at(w->sched, &w->done, hxe_sched_now(w->sched) + scl_periods * hxe_avr_twi_scl_period(w));
}

static void on_done(void *ctx, hxe_time when) {
    hxe_avr_twi *w = ctx;
    (void)when;
    w->busy = false;
    if (w->stopping) {                       /* a STOP: TWSTO clears, TWINT stays clear */
        w->stopping = false;
        w->twcr &= (uint8_t)~TWSTO;
        set_status(w, ST_NONE);
        return;
    }
    set_status(w, w->next_status);
    if (w->next_data >= 0) { w->twdr = (uint8_t)w->next_data; w->next_data = -1; }
    w->twcr |= TWINT;
    irqs(w);
}

static void check_pullups(hxe_avr_twi *w) {
    if (w->pullup_reported) return;
    if (hxe_net_bit(w->sda) && hxe_net_bit(w->scl)) return;
    hxe_log(HXE_WARN, "TWI: START with SDA %s and SCL %s: a real bus needs pull-ups (internal or a resistor) "
            "or it stays low and the TWI hangs; going ahead", hxe_level_name(hxe_net_level(w->sda)),
            hxe_level_name(hxe_net_level(w->scl)));
    w->pullup_reported = true;
}

/* TWCR written with TWINT set: the next step */
static void step(hxe_avr_twi *w) {
    hxe_time now = hxe_sched_now(w->sched);
    if (w->twcr & TWSTO) {
        hxe_i2c_stop(&w->bus, now);
        w->state = TWI_IDLE;
        if (w->twcr & TWSTA) {               /* STOP then START */
            w->twcr &= (uint8_t)~TWSTO;
            check_pullups(w);
            w->state = TWI_STARTED;
            after(w, 2, ST_START);
            return;
        }
        w->stopping = true;
        after(w, 1, ST_NONE);
        return;
    }
    if (w->twcr & TWSTA) {
        check_pullups(w);
        bool repeated = w->state != TWI_IDLE;
        w->state = TWI_STARTED;
        after(w, 1, repeated ? ST_RSTART : ST_START);
        return;
    }
    switch (w->state) {
    case TWI_STARTED: {
        bool read = w->twdr & 1;
        bool ack = hxe_i2c_start(&w->bus, w->twdr >> 1, read, now + 9 * hxe_avr_twi_scl_period(w));
        /* after SLA+W NACK the master may still send data (each byte NACKed: 0x30), per the
           datasheet's table for 0x20; after SLA+R NACK only START or STOP do anything */
        w->state = read ? (ack ? TWI_MR : TWI_HELD) : TWI_MT;
        after(w, 9, read ? (ack ? ST_SLAR_ACK : ST_SLAR_NACK) : (ack ? ST_SLAW_ACK : ST_SLAW_NACK));
        break;
    }
    case TWI_MT: {
        bool ack = hxe_i2c_write(&w->bus, w->twdr, now + 9 * hxe_avr_twi_scl_period(w));
        after(w, 9, ack ? ST_DATA_ACK : ST_DATA_NACK);
        break;
    }
    case TWI_MR: {
        bool ack = w->twcr & TWEA;
        w->next_data = hxe_i2c_read(&w->bus, ack, now + 9 * hxe_avr_twi_scl_period(w));
        after(w, 9, ack ? ST_RDATA_ACK : ST_RDATA_NACK);
        break;
    }
    case TWI_HELD:
        if (!w->held_reported) {
            hxe_log(HXE_WARN, "TWI: TWINT cleared after SLA+R was NACKed (0x48) with neither START nor STOP; "
                    "the datasheet lists only those, so nothing happens and TWINT stays clear");
            w->held_reported = true;
        }
        break;
    default: break;                          /* idle: nothing to do until a START */
    }
}

static uint8_t twi_read(void *dev, unsigned reg, const hxe_access *a) {
    hxe_avr_twi *w = dev;
    (void)a;
    switch (reg) {
    case R_TWBR: return w->twbr;
    case R_TWSR: return w->twsr;
    case R_TWAR: return w->twar;
    case R_TWDR: return w->twdr;
    case R_TWCR: return w->twcr;
    default:     return w->twamr;
    }
}

static void twi_write(void *dev, unsigned reg, uint8_t v, const hxe_access *a) {
    hxe_avr_twi *w = dev;
    (void)a;
    switch (reg) {
    case R_TWBR: w->twbr = v; break;
    case R_TWSR: w->twsr = (uint8_t)((w->twsr & 0xF8) | (v & 3)); break;
    case R_TWAR:
    case R_TWAMR:
        if (reg == R_TWAR) w->twar = v; else w->twamr = v & 0xFE;
        if (v && !w->slave_reported) {
            hxe_log(HXE_WARN, "TWI: an own address was set; slave mode isn't modelled yet (only master)");
            w->slave_reported = true;
        }
        break;
    case R_TWDR:
        if (w->twcr & TWINT) w->twdr = v;
        else w->twcr |= TWWC;                /* written while busy: ignored */
        break;
    case R_TWCR: {
        bool go = v & TWINT;
        uint8_t keep = w->twcr & (TWINT | TWWC);
        if (go) keep &= (uint8_t)~TWINT;     /* write 1 to clear */
        if (go) keep &= (uint8_t)~TWWC;      /* TWWC clears when TWINT is cleared */
        w->twcr = (uint8_t)((v & (TWEA | TWSTA | TWSTO | TWEN | TWIE)) | keep);
        if (!(v & TWEN)) {                   /* off: the TWI lets go of the bus */
            hxe_sched_cancel(w->sched, &w->done);
            if (w->state != TWI_IDLE) hxe_i2c_stop(&w->bus, hxe_sched_now(w->sched));
            w->state = TWI_IDLE;
            w->busy = w->stopping = false;
            w->next_data = -1;
            w->twcr &= (uint8_t)~(TWSTO | TWINT);
            set_status(w, ST_NONE);
        } else if (go && !w->busy) {
            step(w);
        }
        break;
    }
    default: break;
    }
    irqs(w);
}

void hxe_avr_twi_ack(hxe_avr_twi *w, int vec) { (void)w; (void)vec; }   /* TWINT isn't cleared by its vector */

void hxe_avr_twi_init(hxe_avr_twi *w, hxe_avr *cpu, hxe_space *data, uint16_t twbr, int vec,
                      const hxe_net *sda, const hxe_net *scl) {
    *w = (hxe_avr_twi){ .cpu = cpu, .sched = cpu->sched, .vec = vec, .sda = sda, .scl = scl,
                        .twsr = ST_NONE, .twar = 0xFE, .twdr = 0xFF, .next_data = -1 };
    w->bus.name = "TWI";
    hxe_event_init(&w->done, on_done, w);
    hxe_space_map_io(data, twbr + R_TWBR,  "TWBR",  twi_read, twi_write, w, R_TWBR);
    hxe_space_map_io(data, twbr + R_TWSR,  "TWSR",  twi_read, twi_write, w, R_TWSR);
    hxe_space_map_io(data, twbr + R_TWAR,  "TWAR",  twi_read, twi_write, w, R_TWAR);
    hxe_space_map_io(data, twbr + R_TWDR,  "TWDR",  twi_read, twi_write, w, R_TWDR);
    hxe_space_map_io(data, twbr + R_TWCR,  "TWCR",  twi_read, twi_write, w, R_TWCR);
    hxe_space_map_io(data, twbr + R_TWAMR, "TWAMR", twi_read, twi_write, w, R_TWAMR);
}

void hxe_avr_twi_reset(hxe_avr_twi *w) {
    hxe_sched_cancel(w->sched, &w->done);
    if (w->state != TWI_IDLE) hxe_i2c_stop(&w->bus, hxe_sched_now(w->sched));
    w->twbr = 0; w->twsr = ST_NONE; w->twar = 0xFE; w->twdr = 0xFF; w->twcr = 0; w->twamr = 0;
    w->state = TWI_IDLE;
    w->busy = w->stopping = false;
    w->next_data = -1;
    irqs(w);
}
