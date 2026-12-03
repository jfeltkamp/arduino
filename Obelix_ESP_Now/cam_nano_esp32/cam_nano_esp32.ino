#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <AccelStepper.h>

// ===================== Konfiguration =====================
// Pins CNC Shield V4 (Nano-Layout), Arduino-Pinnamen
#define X_STEP_PIN    D2
#define X_DIR_PIN     D5
#define ENABLE_PIN    D8      // LOW = Treiber aktiv

const float MAX_SPEED          = 1000.0;   // Steps/s
const float ACCELERATION       = 1000.0;   // Steps/s^2
const int   JOY_MAX            = 512;      // vX-Bereich: -512 ... 512
const bool  INVERT_DIRECTION   = false;    // true = Vorwärts/Rückwärts tauschen
const unsigned long JOY_TIMEOUT_MS = 3000; // Joystick-Timeout

// ===================== Datenstrukturen =====================
struct __attribute__((packed)) JoystickPacket {
  uint8_t Id;
  int16_t vX;
  int16_t vY;
  int16_t vZ;
};

// ===================== Globale Variablen =====================
AccelStepper stepperX(AccelStepper::DRIVER, X_STEP_PIN, X_DIR_PIN);

portMUX_TYPE dataMux = portMUX_INITIALIZER_UNLOCKED;

// Rohdaten für Serial-Ausgabe (vom Callback gefüllt)
volatile bool g_newRawData = false;
uint8_t       g_rawBuf[250];
int           g_rawLen = 0;
uint8_t       g_rawMac[6];

// Joystick-Daten
volatile int16_t       g_vX = 0;
volatile unsigned long g_lastJoystickMs = 0;
volatile bool          g_joystickSeen = false;

float g_targetSpeed  = 0.0;   // Zielgeschwindigkeit (Steps/s, mit Vorzeichen)
float g_currentSpeed = 0.0;   // aktuelle Geschwindigkeit nach Rampe
unsigned long g_lastRampUs = 0;
bool  g_timeoutActive = false;

// ===================== ESP-NOW Callback (Core 2.x) =====================
void onDataRecv(const uint8_t *mac, const uint8_t *data, int len) {
  portENTER_CRITICAL(&dataMux);

  // Rohdaten für Debug-Ausgabe sichern
  g_rawLen = (len > (int)sizeof(g_rawBuf)) ? (int)sizeof(g_rawBuf) : len;
  memcpy(g_rawBuf, data, g_rawLen);
  for (int i = 0; i < 6; i++) g_rawMac[i] = mac[i];
  g_newRawData = true;

  // Joystick-Paket erkennen (anhand der Länge)
  if (len == (int)sizeof(JoystickPacket)) {
    JoystickPacket jp;
    memcpy(&jp, data, sizeof(jp));
    g_vX = constrain((int)jp.vX, -JOY_MAX, JOY_MAX);
    g_lastJoystickMs = millis();
    g_joystickSeen = true;
  }

  portEXIT_CRITICAL(&dataMux);
}

// ===================== Setup =====================
void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println();
  Serial.println("=== Arduino Nano ESP32 - Stepper per ESP-NOW ===");

  // Treiber aktivieren
  pinMode(ENABLE_PIN, OUTPUT);
  digitalWrite(ENABLE_PIN, LOW);

  // Stepper (Beschleunigung wird im Sketch selbst gerampt)
  stepperX.setMaxSpeed(MAX_SPEED);
  stepperX.setSpeed(0);

  // ESP-NOW
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  Serial.print("MAC-Adresse: ");
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK) {
    Serial.println("FEHLER: esp_now_init fehlgeschlagen");
    while (true) delay(1000);
  }
  esp_now_register_recv_cb(onDataRecv);
  Serial.println("ESP-NOW bereit, warte auf Pakete ...");

  g_lastRampUs = micros();
}

// ===================== Loop =====================
void loop() {
  // --- 1. Empfangene Daten im Serial-Monitor anzeigen (einzeilig) ---
  if (g_newRawData) {
    uint8_t mac[6];
    uint8_t buf[250];
    int len;

    portENTER_CRITICAL(&dataMux);
    len = g_rawLen;
    memcpy(buf, g_rawBuf, len);
    for (int i = 0; i < 6; i++) mac[i] = g_rawMac[i];
    g_newRawData = false;
    portEXIT_CRITICAL(&dataMux);

    Serial.printf("[%lu ms] %02X:%02X:%02X:%02X:%02X:%02X (%d B) ",
                  millis(), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], len);

    if (len == (int)sizeof(JoystickPacket)) {
      JoystickPacket jp;
      memcpy(&jp, buf, sizeof(jp));
      Serial.printf("JOYSTICK Id=%u vX=%d vY=%d vZ=%d\n",
                    jp.Id, jp.vX, jp.vY, jp.vZ);
    } else {
      Serial.print("UNBEKANNT hex=");
      for (int i = 0; i < len; i++) Serial.printf("%02X", buf[i]);
      Serial.print(" ascii=");
      for (int i = 0; i < len; i++) {
        Serial.print((buf[i] >= 32 && buf[i] < 127) ? (char)buf[i] : '.');
      }
      Serial.println();
    }
  }

  // --- 2. Zielgeschwindigkeit bestimmen ---
  int16_t vX;
  unsigned long lastMs;
  bool seen;
  portENTER_CRITICAL(&dataMux);
  vX     = g_vX;
  lastMs = g_lastJoystickMs;
  seen   = g_joystickSeen;
  portEXIT_CRITICAL(&dataMux);

  float newSpeed;
  bool timedOut = (!seen) || (millis() - lastMs > JOY_TIMEOUT_MS);

  if (timedOut || vX == 0) {
    newSpeed = 0.0;
  } else {
    newSpeed = MAX_SPEED * (float)vX / (float)JOY_MAX;
    if (INVERT_DIRECTION) newSpeed = -newSpeed;
  }

  // Timeout-Meldung nur einmal beim Übergang
  if (timedOut && seen && !g_timeoutActive) {
    Serial.println("Joystick-Timeout (>3 s): Geschwindigkeit = 0");
    g_timeoutActive = true;
  } else if (!timedOut) {
    g_timeoutActive = false;
  }

  if (newSpeed != g_targetSpeed) {
    g_targetSpeed = newSpeed;
    Serial.printf("Zielgeschwindigkeit: %.1f Steps/s\n", g_targetSpeed);
  }

  // --- 3. Eigene Rampe: aktuelle Geschwindigkeit -> Zielgeschwindigkeit ---
  unsigned long nowUs = micros();
  float dt = (nowUs - g_lastRampUs) / 1000000.0f;
  g_lastRampUs = nowUs;

  float maxDelta = ACCELERATION * dt;       // maximale Änderung in diesem Zeitschritt
  float diff = g_targetSpeed - g_currentSpeed;
  if (diff > maxDelta)       g_currentSpeed += maxDelta;
  else if (diff < -maxDelta) g_currentSpeed -= maxDelta;
  else                       g_currentSpeed = g_targetSpeed;

  g_currentSpeed = constrain(g_currentSpeed, -MAX_SPEED, MAX_SPEED);

  // --- 4. Stepper mit konstanter Geschwindigkeit pro Zeitschritt bewegen ---
  stepperX.setSpeed(g_currentSpeed);   // setSpeed(0) -> runSpeed() macht keinen Schritt
  stepperX.runSpeed();
}