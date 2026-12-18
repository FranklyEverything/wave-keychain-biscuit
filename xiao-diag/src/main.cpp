// Link diagnostic: reports whether the CH32 side is driving the UART lines, then tries the ISP handshake itself.
#include <Arduino.h>
static int rd(int pin, int mode) { pinMode(pin, mode); delay(5); return digitalRead(pin); }
void setup() { Serial.begin(115200); }
void loop() {
  static bool up = false;
  delay(2000);
  Serial.println("diag alive");
  if (up) Serial1.end();
  up = true;
  Serial.printf("GPIO12 (from CH32 PA9/TX): pulldown=%d pullup=%d | GPIO11 (to CH32 PA10/RX): pulldown=%d pullup=%d\n",
                rd(12, INPUT_PULLDOWN), rd(12, INPUT_PULLUP), rd(11, INPUT_PULLDOWN), rd(11, INPUT_PULLUP));
  Serial1.begin(115200, SERIAL_8N1, 12, 11);
  delay(50);
  while (Serial1.available()) Serial1.read();
  static const uint8_t ident[] = {0x57,0xab,0xa1,0x12,0x00,0x00,0x00,'M','C','U',' ','I','S','P',' ','&',' ','W','C','H','.','C','N',0xb3};
  uint8_t sum = 0; for (int i = 2; i < 23; i++) sum += ident[i];
  Serial1.write(ident, 23); Serial1.write(sum);
  delay(300);
  Serial.print("ISP reply:");
  while (Serial1.available()) Serial.printf(" %02x", Serial1.read());
  Serial.print("\nprobe reply: ");
  Serial1.print("\n?\n"); delay(300);
  while (Serial1.available()) Serial.write(Serial1.read());
  Serial.println();
}
