/* tests/arduino/.../variants/eightanaloginputs/pins_arduino.h -- written for
 * hxemu's tests in the format of an Arduino variant header: the Uno's pins,
 * and A6 and A7, which are analog inputs only (ADC6, ADC7 on a Nano's TQFP). */
#include "../standard/pins_arduino.h"
#undef NUM_ANALOG_INPUTS
#define NUM_ANALOG_INPUTS 8
#define PIN_A6   (20)
#define PIN_A7   (21)
