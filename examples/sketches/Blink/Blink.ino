// examples/sketches/Blink -- the on-board LED, a second on and a second off... at
// 500 ms here, so a run is short. hxemu-run --fqbn arduino:avr:uno --trace LED_BUILTIN
void setup() {
  pinMode(LED_BUILTIN, OUTPUT);
}

void loop() {
  digitalWrite(LED_BUILTIN, HIGH);
  delay(500);
  digitalWrite(LED_BUILTIN, LOW);
  delay(500);
}
