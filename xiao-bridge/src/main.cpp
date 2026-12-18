// Transparent USB-CDC <-> UART bridge (XIAO ESP32-C5) with CH32 mode control
//   D6 / GPIO11 = TX  -> CH32V203 PA10 (USART1_RX, pin 31)
//   D7 / GPIO12 = RX  <- CH32V203 PA9  (USART1_TX, pin 30)
//   D0          -> CH32 BOOT0 (pin 44): high = factory bootloader, low = run user firmware
//   D1          -> CH32 NRST  (pin 7):  pulsed low to reset, otherwise left floating
// The UART side is fixed at 115200 8N1 (what the WCH serial bootloader expects).
//
// Control: the host sends an 8-byte magic prefix followed by one command byte. These bytes are
// swallowed, never forwarded.   'B' = reset into bootloader   'R' = reset into user firmware
#include <Arduino.h>

static const int PIN_TX = 11;
static const int PIN_RX = 12;
static const int PIN_BOOT0 = D0;
static const int PIN_NRST = D1;
static const uint32_t BAUD = 115200;
static const uint8_t MAGIC[8] = {0xF5, 0xA7, 0x3C, 0x9E, 0x42, 0x4B, 0x43, 0x21};

static void resetTarget(bool bootloader) {
  digitalWrite(PIN_BOOT0, bootloader ? HIGH : LOW);
  delay(5);
  digitalWrite(PIN_NRST, LOW);
  pinMode(PIN_NRST, OUTPUT);
  delay(30);
  pinMode(PIN_NRST, INPUT);  // release; the CH32 pulls its own reset line up
  delay(60);
  while (Serial1.available()) Serial1.read();
}

void setup() {
  pinMode(PIN_NRST, INPUT);
  pinMode(PIN_BOOT0, OUTPUT);
  digitalWrite(PIN_BOOT0, LOW);
  Serial.begin(BAUD);
  Serial.setTxTimeoutMs(0);  // never stall the bridge if the host isn't reading
  Serial1.setRxBufferSize(2048);
  Serial1.begin(BAUD, SERIAL_8N1, PIN_RX, PIN_TX);
}

void loop() {
  static uint8_t matched = 0;  // how many magic bytes are currently held back
  static uint32_t heldAt = 0;
  // A real control sequence arrives in one burst. If held bytes sit for 20 ms they were ordinary data.
  if (matched && matched < sizeof(MAGIC) && millis() - heldAt > 20) { Serial1.write(MAGIC, matched); matched = 0; }
  while (Serial.available()) {
    uint8_t b = Serial.read();
    heldAt = millis();
    if (matched == sizeof(MAGIC)) {  // b is the command byte
      matched = 0;
      if (b == 'B') { resetTarget(true); Serial.write("\x06""B"); }
      else if (b == 'R') { resetTarget(false); Serial.write("\x06""R"); }
      Serial.flush();
      continue;
    }
    if (b == MAGIC[matched]) { matched++; continue; }
    // mismatch: pass along whatever was held back, then reconsider this byte
    if (matched) { Serial1.write(MAGIC, matched); matched = 0; }
    if (b == MAGIC[0]) matched = 1; else Serial1.write(b);
  }
  uint8_t buf[256];
  int n = Serial1.available();
  if (n > 0) {
    if (n > (int)sizeof(buf)) n = sizeof(buf);
    n = Serial1.readBytes(buf, n);
    Serial.write(buf, n);
    Serial.flush();
  }
}
