// examples/sketches/WireBME280 -- a BME280 at 0x76 through the Wire library:
// the chip ID, the calibration, one forced measurement, and the datasheet's
// integer compensation, printed once a second.
#include <Wire.h>

const uint8_t ADDR = 0x76;
uint16_t T1, P1;
int16_t T2, T3, P2, P3, P4, P5, P6, P7, P8, P9, H2, H4, H5;
uint8_t H1, H3;
int8_t H6;
int32_t t_fine;

uint8_t read8(uint8_t reg) {
  Wire.beginTransmission(ADDR);
  Wire.write(reg);
  Wire.endTransmission(false);
  Wire.requestFrom(ADDR, (uint8_t)1);
  return Wire.read();
}

void readN(uint8_t reg, uint8_t *buf, uint8_t n) {
  Wire.beginTransmission(ADDR);
  Wire.write(reg);
  Wire.endTransmission(false);
  Wire.requestFrom(ADDR, n);
  for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
}

void write8(uint8_t reg, uint8_t v) {
  Wire.beginTransmission(ADDR);
  Wire.write(reg);
  Wire.write(v);
  Wire.endTransmission();
}

void setup() {
  Serial.begin(115200);
  Wire.begin();
  uint8_t id = read8(0xD0);
  Serial.print(F("chip id 0x"));
  Serial.println(id, HEX);
  uint8_t c[26], h[7];
  readN(0x88, c, 26);
  readN(0xE1, h, 7);
  T1 = c[0] | c[1] << 8; T2 = c[2] | c[3] << 8; T3 = c[4] | c[5] << 8;
  P1 = c[6] | c[7] << 8; P2 = c[8] | c[9] << 8; P3 = c[10] | c[11] << 8; P4 = c[12] | c[13] << 8;
  P5 = c[14] | c[15] << 8; P6 = c[16] | c[17] << 8; P7 = c[18] | c[19] << 8; P8 = c[20] | c[21] << 8;
  P9 = c[22] | c[23] << 8; H1 = c[25];
  H2 = h[0] | h[1] << 8; H3 = h[2]; H4 = (int16_t)((int8_t)h[3] * 16) | (h[4] & 0x0F);
  H5 = (int16_t)((int8_t)h[5] * 16) | (h[4] >> 4); H6 = (int8_t)h[6];
}

int32_t compT(int32_t adc) {
  int32_t v1 = ((((adc >> 3) - ((int32_t)T1 << 1))) * ((int32_t)T2)) >> 11;
  int32_t v2 = (((((adc >> 4) - ((int32_t)T1)) * ((adc >> 4) - ((int32_t)T1))) >> 12) * ((int32_t)T3)) >> 14;
  t_fine = v1 + v2;
  return (t_fine * 5 + 128) >> 8;
}

uint32_t compP(int32_t adc) {
  int64_t v1 = ((int64_t)t_fine) - 128000;
  int64_t v2 = v1 * v1 * (int64_t)P6;
  v2 = v2 + ((v1 * (int64_t)P5) << 17);
  v2 = v2 + (((int64_t)P4) << 35);
  v1 = ((v1 * v1 * (int64_t)P3) >> 8) + ((v1 * (int64_t)P2) << 12);
  v1 = (((((int64_t)1) << 47) + v1)) * ((int64_t)P1) >> 33;
  if (v1 == 0) return 0;
  int64_t p = 1048576 - adc;
  p = (((p << 31) - v2) * 3125) / v1;
  v1 = (((int64_t)P9) * (p >> 13) * (p >> 13)) >> 25;
  v2 = (((int64_t)P8) * p) >> 19;
  p = ((p + v1 + v2) >> 8) + (((int64_t)P7) << 4);
  return (uint32_t)p;
}

uint32_t compH(int32_t adc) {
  int32_t v = t_fine - ((int32_t)76800);
  v = (((((adc << 14) - (((int32_t)H4) << 20) - (((int32_t)H5) * v)) + ((int32_t)16384)) >> 15) *
       (((((((v * ((int32_t)H6)) >> 10) * (((v * ((int32_t)H3)) >> 11) + ((int32_t)32768))) >> 10) +
          ((int32_t)2097152)) * ((int32_t)H2) + 8192) >> 14));
  v = v - (((((v >> 15) * (v >> 15)) >> 7) * ((int32_t)H1)) >> 4);
  v = v < 0 ? 0 : v;
  v = v > 419430400 ? 419430400 : v;
  return (uint32_t)(v >> 12);
}

void loop() {
  write8(0xF2, 0x01);                      // humidity x1
  write8(0xF4, 0x25);                      // temperature x1, pressure x1, forced
  while (read8(0xF3) & 0x08) {}
  uint8_t d[8];
  readN(0xF7, d, 8);
  int32_t ap = (int32_t)d[0] << 12 | (int32_t)d[1] << 4 | d[2] >> 4;
  int32_t at = (int32_t)d[3] << 12 | (int32_t)d[4] << 4 | d[5] >> 4;
  int32_t ah = (int32_t)d[6] << 8 | d[7];
  int32_t t = compT(at);
  uint32_t p = compP(ap) / 256;
  uint32_t h = compH(ah);
  Serial.print(F("T="));
  Serial.print(t / 100);
  Serial.print('.');
  if (t % 100 < 10) Serial.print('0');
  Serial.print(t % 100);
  Serial.print(F(" C  P="));
  Serial.print(p);
  Serial.print(F(" Pa  H="));
  Serial.print(h / 1024);
  Serial.print('.');
  Serial.print((h % 1024) * 10 / 1024);
  Serial.println(F(" %"));
  delay(1000);
}
