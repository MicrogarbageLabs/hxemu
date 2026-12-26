/* hxe_bme280.h -- a Bosch BME280 temperature, pressure and humidity sensor,
 * on I2C (address 0x76 or 0x77) or SPI (4-wire, modes 0 and 3).
 *
 * The board sets the environment (degrees C, Pa, %RH, or functions of time),
 * and the sensor reports it the way the part does: raw ADC values that the
 * datasheet's compensation formulas, with the calibration in its NVM, turn
 * back into those numbers. The raw values are found by inverting those same
 * formulas, so a driver that gets the compensation right reads what was set,
 * to the formulas' resolution, and one that gets it wrong reads nonsense.
 *
 * Its registers as in the datasheet: chip ID 0x60 at 0xD0, soft reset (0xB6 to
 * 0xE0), ctrl_hum (effective at the next ctrl_meas write), status (measuring,
 * im_update), ctrl_meas, config, the data at 0xF7-0xFE, the calibration at
 * 0x88-0xA1 and 0xE1-0xE7. Sleep, forced and normal modes; the measurement
 * takes the datasheet's typical time for the oversampling settings, and
 * normal mode repeats it after t_standby. Oversampling sets the resolution
 * (16 bits at x1 to 20 at x16), the IIR filter smooths temperature and
 * pressure as the datasheet describes, a skipped measurement reads 0x80000
 * (0x8000 for humidity), and data registers don't change during a burst read
 * (an I2C transaction, or CS low), so a burst is consistent. */
#ifndef HXE_BME280_H
#define HXE_BME280_H

#include "core/hxe_i2c.h"
#include "core/hxe_net.h"
#include "core/hxe_spi.h"

typedef struct hxe_bme280_calib {
    uint16_t T1; int16_t T2, T3;
    uint16_t P1; int16_t P2, P3, P4, P5, P6, P7, P8, P9;
    uint8_t  H1; int16_t H2; uint8_t H3; int16_t H4, H5; int8_t H6;
} hxe_bme280_calib;

extern const hxe_bme280_calib hxe_bme280_typical;   /* the datasheet's example values */

typedef double (*hxe_env_fn)(void *ctx, hxe_time t);

typedef struct hxe_bme280 {
    const char  *name;
    hxe_sched   *sched;
    hxe_event    ev;
    hxe_i2c_dev  i2c;            /* attach to a bus with hxe_i2c_attach */
    hxe_spi_dev  spi;            /* or with hxe_spi_attach, its cs set */
    hxe_net_listener cs_lis;
    hxe_bme280_calib cal;

    double       temp_c, press_pa, hum_rh;   /* the environment, unless a function is set */
    hxe_env_fn   temp_fn, press_fn, hum_fn;  /* each with its own context */
    void        *temp_ctx, *press_ctx, *hum_ctx;

    uint8_t      regs[256];
    uint8_t      hum_active;     /* ctrl_hum as of the last ctrl_meas write */
    uint8_t      ptr;            /* the register pointer */
    bool         addr_next;      /* I2C: the next byte written is a register address */
    int          spi_state;      /* 0: control byte next; 1: reading; 2: a write's data next */
    bool         in_burst;       /* data registers are held */
    bool         have_pending;
    uint8_t      pending[8];     /* a result that came during a burst */
    bool         measuring;
    hxe_time     im_update_until;
    int32_t      filt_t, filt_p; /* the IIR filter's state (20-bit raw); -1: start */
    uint64_t     measurements;
} hxe_bme280;

/* addr7: 0x76 (SDO to ground) or 0x77 (SDO to the supply) */
void hxe_bme280_init(hxe_bme280 *b, const char *name, hxe_sched *s, uint8_t addr7);
/* for SPI: CSB's net; then hxe_spi_attach(bus, &b->spi) */
void hxe_bme280_spi_cs(hxe_bme280 *b, hxe_net *cs);
void hxe_bme280_set_calib(hxe_bme280 *b, const hxe_bme280_calib *c);

/* the datasheet's compensation (section 4.2.3, the integer versions), for
 * checks: temperature in 0.01 C, pressure in Pa/256, humidity in %RH/1024 */
int32_t  hxe_bme280_comp_t(const hxe_bme280_calib *c, int32_t adc_t, int32_t *t_fine);
uint32_t hxe_bme280_comp_p(const hxe_bme280_calib *c, int32_t adc_p, int32_t t_fine);
uint32_t hxe_bme280_comp_h(const hxe_bme280_calib *c, int32_t adc_h, int32_t t_fine);

#endif
