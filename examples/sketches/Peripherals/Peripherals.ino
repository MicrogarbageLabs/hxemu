// examples/sketches/Peripherals -- the rest of the core a sketch leans on:
// analogRead, attachInterrupt on a button (INPUT_PULLUP), tone() on a
// buzzer, the EEPROM library (a boot counter) and micros(). Reports on Serial.
#include <EEPROM.h>

volatile unsigned presses = 0;
void pressed() { presses++; }

void setup() {
  Serial.begin(115200);
  uint8_t boots = EEPROM.read(0);
  EEPROM.write(0, boots + 1);
  Serial.print(F("boots before this one: "));
  Serial.println(boots);
  Serial.print(F("A0 reads "));
  Serial.println(analogRead(A0));
  pinMode(2, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(2), pressed, FALLING);
  unsigned long t0 = micros();
  delay(10);
  Serial.print(F("delay(10) took "));
  Serial.print(micros() - t0);
  Serial.println(F(" us"));
  tone(9, 1000, 300);
}

void loop() {
  static unsigned shown = 0;
  if (presses != shown) {
    shown = presses;
    Serial.print(F("presses: "));
    Serial.println(shown);
  }
}
