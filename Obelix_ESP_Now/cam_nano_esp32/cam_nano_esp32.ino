#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <AccelStepper.h>

// ======================= Konfiguration =======================

// Pins (Arduino Nano ESP32 auf Keyestudio CNC Shield V4, X-Achse)
#define X_STEP_PIN   D2
#define X_DIR_PIN    D5
#define ENABLE_PIN   D8      // LOW = Treiber aktiv

// Motorparameter
const float MAX_SPEED_STEPS = 1000.0;   // Steps/s
const float ACCELERATION    = 1000.0;   // Steps/s^2

// Richtung umkehren? true = Vorwärts/Rückwärts vertauscht
const bool INVERT_DIRECTION = false;

// Timeout für Joystick-Pakete
const unsigned long JOYSTICK_TIMEOUT_MS = 3000;

// Joystick-Wertebereich
const int JOY_MAX = 512;

// ======================= Datenstrukturen =======================

// Datenpaket vom Joystick (muss auf Senderseite identisch sein!)
typedef struct {
  int vX;
} JoystickData;

// ACHTUNG: Die Struktur der Ausrichtungssteuerung ist noch nicht definiert.
// Platzhalter: Rohdaten werden als Hex-Dump angezeigt.

// ======================= Globale Variablen =======================

AccelStepper stepperX(AccelStepper::DRIVER, X_STEP_PIN, X_DIR_PIN);

// Vom Callback gesetzt, in loop() ausgewertet
volatile int           g_vX              = 0;
volatile bool          g_newJoystickData = false;
volatile unsigned long g_lastJoystickMs  = 0;

// Für die Ausgabe empfangener Rohdaten im Serial-Monitor
volatile bool    g_newRawData = false;
volatile uint8_t g_rawMac[6];
volatile int     g_rawLen = 0;
uint8_t          g_rawBuf[250];   // ESP-NOW max. 250 Bytes

portMUX_TYPE dataMux = portMUX_INITIALIZER_UNLOCKED;

bool stoppedByTimeout = false;

// ======================= ESP-NOW Callback =======================

void onDataRecv(const uint8_t *mac, const uint8_t *data, int len) {
  portENTER_CRITICAL(&dataMux);

  // Rohdaten für Debug-Ausgabe sichern
  g_rawLen = (len > (int)sizeof(g_rawBuf)) ? sizeof(g_rawBuf) : len;
  memcpy(g_rawBuf, data, g_rawLen);
  for (int i = 0; i < 6; i++) g_rawMac[i] = mac[i];
  g_newRawData = true;

  // Joystick-Paket erkennen (anhand der Länge)
  if (len == sizeof(JoystickData)) {
    JoystickData jd;
    memcpy(&jd, data, sizeof(jd));
    g_vX = constrain(jd.vX, -JOY_MAX, JOY_MAX);
    g_lastJoystickMs  = millis();
    g_newJoystickData = true;
  }

  portEXIT_CRITICAL(&dataMux);
}

// ======================= Hilfsfunktionen =======================

void setMotorSpeedFromJoystick(int vX) {
  if (vX == 0) {
    stepperX.setSpeed(0);
    stepperX.stop();
    return;
  }
  if (INVERT_DIRECTION) vX = -vX;

  float target = (float)vX / (float)JOY_MAX * MAX_SPEED_STEPS;
  stepperX.setSpeed(target);   // wird unten durch Beschleunigungs-Logik genutzt
}

// ======================= Setup =======================

void setup() {
  Serial.begin(115200);
  unsigned long t0 = millis();
  while (!Serial && millis() - t0 < 3000) { delay(10); }

  Serial.println();
  Serial.println("=== Nano ESP32 Stepper-Steuerung (ESP-NOW) ===");

  // Treiber aktivieren
  pinMode(ENABLE_PIN, OUTPUT);
  digitalWrite(ENABLE_PIN, LOW);

  // Stepper konfigurieren
  stepperX.setMaxSpeed(MAX_SPEED_STEPS);
  stepperX.setAcceleration(ACCELERATION);
  stepperX.setSpeed(0);

  // ESP-NOW initialisieren
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();

  Serial.print("MAC-Adresse dieses Geraets: ");
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK) {
    Serial.println("FEHLER: ESP-NOW Initialisierung fehlgeschlagen!");
    while (true) { delay(1000); }
  }
  esp_now_register_recv_cb(onDataRecv);

  g_lastJoystickMs = millis();
  Serial.println("Bereit. Warte auf Daten...");
}

// ======================= Loop =======================

// Aktuelle Zielgeschwindigkeit (mit Vorzeichen) in Steps/s
float targetSpeed = 0.0;

void loop() {
  // --- 1. Empfangene Daten im Serial-Monitor anzeigen ---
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

    if (len == sizeof(JoystickData)) {
      JoystickData jd;
      memcpy(&jd, buf, sizeof(jd));
      Serial.printf("JOYSTICK vX=%d (%.0f%%)\n", jd.vX, 100.0f * jd.vX / JOY_MAX);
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

  // --- 2. Neue Joystick-Daten auswerten ---
  if (g_newJoystickData) {
    int vX;
    portENTER_CRITICAL(&dataMux);
    vX = g_vX;
    g_newJoystickData = false;
    portEXIT_CRITICAL(&dataMux);

    stoppedByTimeout = false;

    if (vX == 0) {
      targetSpeed = 0.0;
    } else {
      int v = INVERT_DIRECTION ? -vX : vX;
      targetSpeed = (float)v / (float)JOY_MAX * MAX_SPEED_STEPS;
    }
    Serial.printf("Zielgeschwindigkeit: %.1f Steps/s\n", targetSpeed);
  }

  // --- 3. Timeout-Überwachung (3 s ohne Joystick-Paket) ---
  unsigned long lastMs;
  portENTER_CRITICAL(&dataMux);
  lastMs = g_lastJoystickMs;
  portEXIT_CRITICAL(&dataMux);

  if (!stoppedByTimeout && (millis() - lastMs > JOYSTICK_TIMEOUT_MS)) {
    targetSpeed = 0.0;
    stoppedByTimeout = true;
    Serial.println("TIMEOUT: Kein Joystick-Paket seit 3 s -> Geschwindigkeit = 0");
  }

  // --- 4. Geschwindigkeit mit Beschleunigungsrampe anpassen ---
  static float currentSpeed = 0.0;
  static unsigned long lastRampUs = micros();

  unsigned long nowUs = micros();
  float dt = (nowUs - lastRampUs) / 1000000.0f;
  lastRampUs = nowUs;

  float maxDelta = ACCELERATION * dt;
  if (currentSpeed < targetSpeed) {
    currentSpeed = min(currentSpeed + maxDelta, targetSpeed);
  } else if (currentSpeed > targetSpeed) {
    currentSpeed = max(currentSpeed - maxDelta, targetSpeed);
  }

  stepperX.setSpeed(currentSpeed);
  stepperX.runSpeed();   // erzeugt Steps mit konstanter Geschwindigkeit
}
