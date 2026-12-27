// examples/sketches/SerialEcho -- Serial at 115200: a greeting, the time
// millis() says after a delay, then every line typed comes back in capitals.
void setup() {
  Serial.begin(115200);
  Serial.println(F("hello from an Arduino in hxemu"));
  delay(100);
  Serial.print(F("millis after delay(100): "));
  Serial.println(millis());
}

void loop() {
  if (Serial.available()) {
    char c = Serial.read();
    Serial.write(toupper(c));
  }
}
