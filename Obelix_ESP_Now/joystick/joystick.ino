#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_now.h>
#include <AsterixConfig.h>

// ---------- Anpassen ----------
const int PIN_X = 35;
const int PIN_Y = 34;
const int PIN_Z = 32;
const int TASTER = 27;
const int TWEAK = 26;

uint32_t sequence_count = 0;

// ---------- Kalibrierung und Signalverarbeitung ----------
const int CALIBRATION_SAMPLES = 200;
const int CALIBRATION_DELAY_MS = 10;

// An die reale Ruhe-Streuung anpassen
const int DEAD_ZONE = 150;

// ADC-Grenzen für die Skalierung.
// Bei Bedarf durch gemessene Werte an den Joystick-Endanschlägen ersetzen.
const int ADC_MIN = 0;
const int ADC_MAX = 4095;

// Der Filter läuft unabhängig vom Sendeintervall.
const unsigned long FILTER_INTERVAL_MS = 5;
const float ALPHA = 0.15f;

// 5 Pakete pro Sekunde
const unsigned long SEND_INTERVAL_MS = 200;

// Nur wenn ein Wert sich um mindestens 3 ändert,
// übernehmen wir den neuen Wert.
const int MIN_CHANGE = 3;

// ---------- Zustand ----------
float centerX = 0.0f;
float centerY = 0.0f;
float centerZ = 0.0f;

// ---------- Invertierung ----------
int8_t invertX = -1; // Kann entweder 1 oder -1 sein.
int8_t invertY = -1;
int8_t invertZ = 1;

float filteredDeltaX = 0.0f;
float filteredDeltaY = 0.0f;
float filteredDeltaZ = 0.0f;

int16_t lastSentX = 0;
int16_t lastSentY = 0;
int16_t lastSentZ = 0;

bool joystickWasActive = false;
uint8_t zeroPacketsRemaining = 0;

unsigned long lastFilterTime = 0;
unsigned long lastSendTime = 0;

// ---------- Hilfsfunktionen ----------

bool addPeer(const uint8_t *mac) {
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = SYSTEM_WIFI_CHANNEL;
  peer.encrypt = false;

  return esp_now_add_peer(&peer) == ESP_OK;
}

int readAxisAverage(int pin)
{
  const int samples = 8;
  long sum = 0;

  for (int i = 0; i < samples; i++)
  {
    sum += analogRead(pin);
  }

  return sum / samples;
}

void calibrateJoystick()
{
  Serial.println();
  Serial.println("Kalibrierung: Joystick bitte loslassen und nicht beruehren.");

  delay(1000);

  long sumX = 0;
  long sumY = 0;
  long sumZ = 0;

  for (int i = 0; i < CALIBRATION_SAMPLES; i++)
  {
    sumX += analogRead(PIN_X);
    sumY += analogRead(PIN_Y);
    sumZ += analogRead(PIN_Z);
    delay(CALIBRATION_DELAY_MS);
  }

  centerX = (float)sumX / CALIBRATION_SAMPLES;
  centerY = (float)sumY / CALIBRATION_SAMPLES;
  centerZ = (float)sumZ / CALIBRATION_SAMPLES;

  filteredDeltaX = 0.0f;
  filteredDeltaY = 0.0f;
  filteredDeltaZ = 0.0f;

  Serial.print("Mittelpunkt X: ");
  Serial.println(centerX, 1);

  Serial.print("Mittelpunkt Y: ");
  Serial.println(centerY, 1);

  Serial.print("Mittelpunkt Z: ");
  Serial.println(centerZ, 1);
}

// Achsenspezifische Skalierung, damit X und Y ihren eigenen
// kalibrierten Mittelpunkt verwenden.
int16_t scaleAxisForCenter(float delta, float center)
{
  if (fabsf(delta) <= DEAD_ZONE)
  {
    return 0;
  }

  const float magnitude = fabsf(delta) - DEAD_ZONE;

  float availableRange;

  if (delta > 0)
  {
    availableRange = ADC_MAX - center - DEAD_ZONE;
  }
  else
  {
    availableRange = center - ADC_MIN - DEAD_ZONE;
  }

  if (availableRange <= 0.0f)
  {
    return 0;
  }

  float scaled = magnitude * 512.0f / availableRange;

  if (scaled < 1.0f)
  {
    scaled = 1.0f;
  }

  if (scaled > 512.0f)
  {
    scaled = 512.0f;
  }

  int16_t result = (int16_t)lroundf(scaled);

  return (delta > 0) ? result : -result;
}

bool isOutsideDeadZone(float delta)
{
  return fabsf(delta) > DEAD_ZONE;
}

void sendPacket(int16_t x, int16_t y, int16_t z)
{
  const int8_t ziel = (digitalRead(TWEAK) == LOW) ? DST_FOCUS : DST_ALIGN;
  EspNowMessage packet = {};
  packet.type     = MSG_RUN_SPEED;
  packet.source   = SRC_JOYSTICK;
  packet.target   = ziel;
  packet.flags    = AXIS_X | AXIS_Y | AXIS_Z; // immer alle Achsen, auch mit 0
  packet.sequence = sequence_count++;
  packet.x = x * invertX;
  packet.y = y * invertY;
  packet.z = z * invertZ;

  // INPUT_PULLUP: LOW bedeutet, dass der Schalter nach GND geschlossen ist.
  const uint8_t *zielMac = (ziel == DST_ALIGN) ? MAC_ALIGN : MAC_FOCUS;

  esp_err_t result = esp_now_send(
    zielMac,
    reinterpret_cast<const uint8_t *>(&packet),
    sizeof(packet)
  );

  if (result != ESP_OK) {
    Serial.printf("Senden fehlgeschlagen, Fehlercode: %d\n", result);
  }

  Serial.print("Sendestatus: ");
  Serial.print(result == ESP_OK ? "ESP-NOW OK" : "Fehler");
  if (digitalRead(TASTER) == LOW) {
    Serial.print("Taster gedrückt, ");
  } else {
    Serial.print("Taster aus, ");
  }
  if (digitalRead(TWEAK) == LOW) {
    Serial.println("Weiche YEY");
  } else {
    Serial.println("Weiche Nope");
  }
}

void setup()
{
  Serial.begin(115200);
  delay(500);

  analogReadResolution(12);

  pinMode(PIN_X, INPUT);
  pinMode(PIN_Y, INPUT);
  pinMode(PIN_Z, INPUT);

  pinMode(TASTER, INPUT_PULLUP);
  pinMode(TWEAK, INPUT_PULLUP);

  calibrateJoystick();

  WiFi.mode(WIFI_STA);
  // ESP-NOW-Kanal festlegen
  esp_wifi_set_channel(SYSTEM_WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);
  
  delay(1000);
  Serial.print("Sender-MAC: ");
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK) {
    Serial.println("Fehler: ESP-NOW konnte nicht gestartet werden.");
    return;
  }

  if (!addPeer(MAC_ALIGN)) {
    Serial.println("Fehler: Peer A konnte nicht hinzugefügt werden.");
  }

  if (!addPeer(MAC_FOCUS)) {
    Serial.println("Fehler: Peer B konnte nicht hinzugefügt werden.");
  }
}

void loop()
{
  const unsigned long now = millis();

  // Messung und Filterung laufen alle 5 ms, nicht nur beim Senden.
  if (now - lastFilterTime >= FILTER_INTERVAL_MS)
  {
    lastFilterTime = now;

    const int rawX = readAxisAverage(PIN_X);
    const int rawY = readAxisAverage(PIN_Y);
    const int rawZ = readAxisAverage(PIN_Z);

    const float deltaX = rawX - centerX;
    const float deltaY = rawY - centerY;
    const float deltaZ = rawZ - centerZ;

    filteredDeltaX += ALPHA * (deltaX - filteredDeltaX);
    filteredDeltaY += ALPHA * (deltaY - filteredDeltaY);
    filteredDeltaZ += ALPHA * (deltaZ - filteredDeltaZ);
  }

  // Pakete höchstens fünfmal pro Sekunde senden.
  if (now - lastSendTime < SEND_INTERVAL_MS)
  {
    return;
  }

  lastSendTime = now;

  const bool active =
    isOutsideDeadZone(filteredDeltaX) ||
    isOutsideDeadZone(filteredDeltaY) ||
    isOutsideDeadZone(filteredDeltaZ);

  // Übergang von ausgelenkt zu Ruheposition:
  // anschließend genau fünf Nullpakete senden.
  if (joystickWasActive && !active)
  {
    zeroPacketsRemaining = 5;
    lastSentX = 0;
    lastSentY = 0;
    lastSentZ = 0;
  }

  joystickWasActive = active;

  if (zeroPacketsRemaining > 0)
  {
    sendPacket(0, 0, 0);
    zeroPacketsRemaining--;
    return;
  }

  // In Ruhe und nachdem die fünf Nullpakete gesendet wurden:
  // nichts mehr senden.
  if (!active)
  {
    return;
  }

  const int16_t mappedX = scaleAxisForCenter(filteredDeltaX, centerX);
  const int16_t mappedY = scaleAxisForCenter(filteredDeltaY, centerY);
  const int16_t mappedZ = scaleAxisForCenter(filteredDeltaZ, centerZ);

  // Änderungen kleiner als 3 bleiben auf dem zuletzt gesendeten Wert.
  // Die Achsen werden unabhängig voneinander behandelt.
  if (abs(mappedX - lastSentX) >= MIN_CHANGE)
  {
    lastSentX = mappedX;
  }

  if (abs(mappedY - lastSentY) >= MIN_CHANGE)
  {
    lastSentY = mappedY;
  }

  if (abs(mappedZ - lastSentZ) >= MIN_CHANGE)
  {
    lastSentZ = mappedZ;
  }

  sendPacket(lastSentX, lastSentY, lastSentZ);
}
