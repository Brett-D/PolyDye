// PolyDye ESP32-S3 boot helper for Arduino Uno / Nano / Mega
//
// The Arduino's USB-serial chip talks to the ESP32 directly through D0/D1.
// This sketch never calls Serial.begin(), so D0/D1 stay high-impedance and the
// ATmega only drives the ESP32's EN and IO0 lines, open-drain style:
// pulled LOW or released, never driven to 5 V.
//
// When the PC opens the COM port the Arduino auto-resets (Uno/Nano) and
// setup() resets the ESP32:
//   D2 jumpered to GND -> ESP32 starts in download mode (for esptool)
//   D2 open            -> ESP32 restarts normally (boot log from the start)
// On a Mega, use the RESET button instead (see README section E).
//
// Wiring (power the PolyDye board from its own J4 supply):
//   Arduino D0 --10k--+-- J1.2 (ESP RXD0)      5 V -> ~3.2 V divider
//                     +--20k-- GND
//   Arduino D1 --1k------ J1.3 (ESP TXD0)      series protection
//   Arduino D4 ---------- J1.1 (EN)
//   Arduino D5 ---------- J1.4 (IO0 / BOOT)
//   Arduino GND --------- J1.5 (GND)
//   Arduino D2 -- jumper to GND for download mode
// Do NOT connect the Arduino's 5V or 3V3 pins to the PolyDye board.
//
// Hybrid option: keep an FT232 (3.3 V) on J1.2/J1.3 for the serial data and
// wire only D4, D5, D2 and GND from the Arduino. Leave D0/D1 unconnected.

const uint8_t PIN_EN = 4;
const uint8_t PIN_IO0 = 5;
const uint8_t PIN_MODE = 2;

// pinMode(INPUT) clears the PORT bit too, so a released pin is high-Z without pull-up.
static void release(uint8_t pin) { pinMode(pin, INPUT); }

static void pullLow(uint8_t pin) {
  digitalWrite(pin, LOW);
  pinMode(pin, OUTPUT);
}

void setup() {
  release(PIN_EN);
  release(PIN_IO0);
  pinMode(PIN_MODE, INPUT_PULLUP);
  pinMode(LED_BUILTIN, OUTPUT);
  delay(5);

  const bool download = digitalRead(PIN_MODE) == LOW;

  if (download) pullLow(PIN_IO0);
  pullLow(PIN_EN);
  delay(100);
  release(PIN_EN);
  delay(100);  // ESP32-S3 latches its strapping pins when EN rises
  release(PIN_IO0);

  digitalWrite(LED_BUILTIN, download ? HIGH : LOW);
}

void loop() {}
