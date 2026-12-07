#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <AccelStepper.h>
#include <ArduinoJson.h>   // ArduinoJson Version 7

// ===================== Konfiguration =====================
// Pins CNC Shield V4 (Nano-Layout), Arduino-Pinnamen
#define X_STEP_PIN    D2
#define X_DIR_PIN     D5
#define ENABLE_PIN    D8      // LOW = Treiber aktiv

const uint8_t ESP_ID = 1;                  // eigene ID dieses Nano

const float MAX_SPEED          = 1000.0;   // Steps/s
const float ACCELERATION       = 1000.0;   // Steps/s^2
const int   JOY_MAX            = 512;      // vX-Bereich: -512 ... 512
const bool  INVERT_DIRECTION   = false;    // true = Vorwärts/Rückwärts tauschen
const unsigned long JOY_TIMEOUT_MS = 3000; // Timeout ohne neue Daten

// ===================== Andere ESP32-Module =====================
// MAC-Adressen werden später eingetragen.
// Solange eine Adresse 00:00:00:00:00:00 ist, wird an dieses Modul nichts gesendet.
struct EspModule {
  uint8_t     id;
  const char *name;
  uint8_t     mac[6];
};

// Eigene Mac-Adresse: { 0x20, 0x6E, 0xF1, 0x32, 0x4E, 0xAC };
EspModule modules[] = {
  { 2, "Ausrichtung", { 0xE4, 0xB0, 0x63, 0xAD, 0xCA, 0xB4 } },
  { 3, "Joystick",    { 0x28, 0x56, 0x2F, 0x49, 0xE2, 0xC0 } },
};
const int MODULE_COUNT = sizeof(modules) / sizeof(modules[0]);

// ===================== Datenstrukturen =====================
// So sieht ein Paket "auf dem Funkweg" aus (binär, 8 Bytes)
struct __attribute__((packed)) JoystickPacket {
  uint8_t Id;   // Absender
  uint8_t To;   // Empfänger
  int16_t vX;
  int16_t vY;
  int16_t vZ;
};

// Ein per ESP-NOW empfangenes Rohpaket (für die Queue)
struct EspNowRxItem {
  uint8_t mac[6];
  int     len;
  uint8_t data[250];   // 250 Bytes = maximale ESP-NOW-Nutzlast
};

// ===================== Globale Variablen =====================
AccelStepper stepperX(AccelStepper::DRIVER, X_STEP_PIN, X_DIR_PIN);

QueueHandle_t g_rxQueue;               // ESP-NOW-Callback -> loop()

// Serieller Empfangspuffer (eine JSON-Zeile)
char   g_lineBuf[256];
size_t g_lineLen = 0;
bool   g_lineOverflow = false;

// Zustand der Motorsteuerung (wird nur in loop() benutzt)
int16_t       g_vX = 0;
unsigned long g_lastJoystickMs = 0;
bool          g_joystickSeen = false;
bool          g_timeoutActive = false;

float g_targetSpeed  = 0.0;   // Zielgeschwindigkeit (Steps/s, mit Vorzeichen)
float g_currentSpeed = 0.0;   // aktuelle Geschwindigkeit nach Rampe
unsigned long g_lastRampUs = 0;


// ##########################################################
// #  Hilfsfunktionen: Ausgabe an den Raspi (immer JSON)    #
// ##########################################################

// Debug-/Statusmeldung als {"Log":"..."} senden (funktioniert wie printf)
void sendLog(const char *fmt, ...) {
  char text[200];
  va_list args;
  va_start(args, fmt);
  vsnprintf(text, sizeof(text), fmt, args);
  va_end(args);

  JsonDocument doc;
  doc["Log"] = text;
  serializeJson(doc, Serial);
  Serial.println();             // Zeilenende = Ende des JSON-Objekts
}

String macToString(const uint8_t *mac) {
  char s[18];
  snprintf(s, sizeof(s), "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return String(s);
}

bool macIsSet(const uint8_t *mac) {
  for (int i = 0; i < 6; i++) if (mac[i] != 0) return true;
  return false;
}


// ##########################################################
// #  Umwandlung: JSON  <->  JoystickPacket                 #
// ##########################################################

// JSON-Objekt (vom Raspi) -> JoystickPacket
JoystickPacket jsonToPacket(const JsonDocument &doc) {
  JoystickPacket jp;
  jp.Id = doc["Id"] | ESP_ID;     // fehlt "Id", gilt der Nano als Absender
  jp.To = doc["To"] | 0;
  jp.vX = constrain((int)(doc["vX"] | 0), -32768, 32767);
  jp.vY = constrain((int)(doc["vY"] | 0), -32768, 32767);
  jp.vZ = constrain((int)(doc["vZ"] | 0), -32768, 32767);
  return jp;
}

// JoystickPacket (von ESP-NOW) -> JSON-Zeile an den Raspi
void sendPacketToRaspi(const JoystickPacket &jp, const uint8_t *mac) {
  JsonDocument doc;
  doc["Src"] = "espnow";
  doc["Mac"] = macToString(mac);
  doc["Id"]  = jp.Id;
  doc["To"]  = jp.To;
  doc["vX"]  = jp.vX;
  doc["vY"]  = jp.vY;
  doc["vZ"]  = jp.vZ;
  serializeJson(doc, Serial);
  Serial.println();
}


// ##########################################################
// #  Paketverarbeitung                                     #
// ##########################################################

// Gemeinsame Funktion: Ein Paket ist für den Nano bestimmt -> Motor steuern.
// Egal, ob es vom Raspi oder per ESP-NOW kam.
void applyJoystickPacket(const JoystickPacket &jp) {
  g_vX = constrain((int)jp.vX, -JOY_MAX, JOY_MAX);
  g_lastJoystickMs = millis();
  g_joystickSeen = true;
}

// Paket per ESP-NOW an das Modul mit der ID jp.To weiterleiten
void forwardToEsp(const JoystickPacket &jp) {
  for (int i = 0; i < MODULE_COUNT; i++) {
    if (modules[i].id != jp.To) continue;

    if (!macIsSet(modules[i].mac)) {
      sendLog("Weiterleitung an %s (ID %u) nicht moeglich: MAC fehlt",
              modules[i].name, jp.To);
      return;
    }
    esp_err_t res = esp_now_send(modules[i].mac, (const uint8_t *)&jp, sizeof(jp));
    if (res != ESP_OK) {
      sendLog("esp_now_send an %s fehlgeschlagen (Fehler %d)", modules[i].name, res);
    }
    return;
  }
  sendLog("Unbekannte Ziel-ID To=%u, Paket verworfen", jp.To);
}

// Eine komplette JSON-Zeile vom Raspi auswerten
void handleRaspiLine(const char *line) {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, line);
  if (err) {
    sendLog("JSON-Fehler: %s", err.c_str());
    return;
  }
  if (!doc["To"].is<int>()) {
    sendLog("JSON ohne gueltiges 'To' ignoriert");
    return;
  }

  JoystickPacket jp = jsonToPacket(doc);

  if (jp.To == ESP_ID) {
    applyJoystickPacket(jp);     // für mich -> wie ESP-NOW-Paket behandeln
  } else {
    forwardToEsp(jp);            // für ein anderes Modul -> weiterleiten
  }
}

// Ein per ESP-NOW empfangenes Paket auswerten
void handleEspNowPacket(const EspNowRxItem &item) {
  if (item.len != (int)sizeof(JoystickPacket)) {
    sendLog("Unbekanntes ESP-NOW-Paket von %s (%d Bytes)",
            macToString(item.mac).c_str(), item.len);
    return;
  }

  JoystickPacket jp;
  memcpy(&jp, item.data, sizeof(jp));

  sendPacketToRaspi(jp, item.mac);   // Raspi bekommt alles mit

  // HINWEIS: Bisher wurde jedes Joystick-Paket ausgeführt.
  // Jetzt nur noch, wenn es an diesen Nano adressiert ist.
  if (jp.To == ESP_ID) {
    applyJoystickPacket(jp);
  }
}


// ##########################################################
// #  Empfang                                               #
// ##########################################################

// ESP-NOW-Callback (Core 2.x). Läuft im WLAN-Task, NICHT in loop().
// Darum hier nur das Paket in die Queue legen, sonst nichts.
void onDataRecv(const uint8_t *mac, const uint8_t *data, int len) {
  EspNowRxItem item;
  memcpy(item.mac, mac, 6);
  item.len = min(len, (int)sizeof(item.data));
  memcpy(item.data, data, item.len);
  xQueueSend(g_rxQueue, &item, 0);   // Queue voll -> Paket verwerfen, nicht warten
}

// Alle wartenden ESP-NOW-Pakete abarbeiten
void receiveFromEspNow() {
  EspNowRxItem item;
  while (xQueueReceive(g_rxQueue, &item, 0) == pdTRUE) {
    handleEspNowPacket(item);
  }
}

// Zeichen vom Raspi einlesen, ohne zu blockieren.
// Ein '\n' beendet ein JSON-Objekt.
void receiveFromRaspi() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();

    if (c == '\r') continue;          // Windows-Zeilenende ignorieren

    if (c == '\n') {
      if (g_lineOverflow) {
        sendLog("Zeile zu lang, verworfen");
      } else if (g_lineLen > 0) {
        g_lineBuf[g_lineLen] = '\0';
        handleRaspiLine(g_lineBuf);
      }
      g_lineLen = 0;
      g_lineOverflow = false;
      continue;
    }

    if (g_lineLen < sizeof(g_lineBuf) - 1) {
      g_lineBuf[g_lineLen++] = c;
    } else {
      g_lineOverflow = true;          // Rest der Zeile wegwerfen
    }
  }
}


// ##########################################################
// #  Motorsteuerung                                        #
// ##########################################################

// Aus vX und Timeout die Zielgeschwindigkeit bestimmen
void updateTargetSpeed() {
  bool timedOut = (!g_joystickSeen) || (millis() - g_lastJoystickMs > JOY_TIMEOUT_MS);

  float newSpeed = 0.0;
  if (!timedOut && g_vX != 0) {
    newSpeed = MAX_SPEED * (float)g_vX / (float)JOY_MAX;
    if (INVERT_DIRECTION) newSpeed = -newSpeed;
  }

  // Timeout-Meldung nur einmal beim Übergang
  if (timedOut && g_joystickSeen && !g_timeoutActive) {
    sendLog("Timeout (>3 s): Geschwindigkeit = 0");
    g_timeoutActive = true;
  } else if (!timedOut) {
    g_timeoutActive = false;
  }

  if (newSpeed != g_targetSpeed) {
    g_targetSpeed = newSpeed;
    sendLog("Zielgeschwindigkeit: %.1f Steps/s", g_targetSpeed);
  }
}

// Eigene Rampe: aktuelle Geschwindigkeit -> Zielgeschwindigkeit
void updateRamp() {
  unsigned long nowUs = micros();
  float dt = (nowUs - g_lastRampUs) / 1000000.0f;
  g_lastRampUs = nowUs;

  float maxDelta = ACCELERATION * dt;   // maximale Änderung in diesem Zeitschritt
  float diff = g_targetSpeed - g_currentSpeed;
  if (diff > maxDelta)       g_currentSpeed += maxDelta;
  else if (diff < -maxDelta) g_currentSpeed -= maxDelta;
  else                       g_currentSpeed = g_targetSpeed;

  g_currentSpeed = constrain(g_currentSpeed, -MAX_SPEED, MAX_SPEED);
}


// ##########################################################
// #  Setup                                                 #
// ##########################################################

void setupEspNowPeers() {
  for (int i = 0; i < MODULE_COUNT; i++) {
    if (!macIsSet(modules[i].mac)) {
      sendLog("Modul %s (ID %u): noch keine MAC eingetragen",
              modules[i].name, modules[i].id);
      continue;
    }
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, modules[i].mac, 6);
    peer.channel = 0;        // 0 = aktueller WLAN-Kanal
    peer.encrypt = false;
    if (esp_now_add_peer(&peer) != ESP_OK) {
      sendLog("Peer %s konnte nicht angelegt werden", modules[i].name);
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  sendLog("=== Arduino Nano ESP32 - Stepper + ESP-NOW-Bruecke, ESP_ID=%u ===", ESP_ID);

  // Treiber aktivieren
  pinMode(ENABLE_PIN, OUTPUT);
  digitalWrite(ENABLE_PIN, LOW);

  // Stepper (Beschleunigung wird im Sketch selbst gerampt)
  stepperX.setMaxSpeed(MAX_SPEED);
  stepperX.setSpeed(0);

  // Queue für ESP-NOW-Pakete (max. 10 wartende Pakete)
  g_rxQueue = xQueueCreate(10, sizeof(EspNowRxItem));

  // ESP-NOW
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  sendLog("MAC-Adresse: %s", WiFi.macAddress().c_str());

  if (esp_now_init() != ESP_OK) {
    sendLog("FEHLER: esp_now_init fehlgeschlagen");
    while (true) delay(1000);
  }
  esp_now_register_recv_cb(onDataRecv);
  setupEspNowPeers();
  sendLog("Bereit.");

  g_lastRampUs = micros();
}


// ##########################################################
// #  Loop: der Nano macht der Reihe nach ...               #
// ##########################################################

void loop() {
  receiveFromEspNow();   // 1. Pakete von anderen ESP32 abholen
  receiveFromRaspi();    // 2. JSON-Zeilen vom Raspi einlesen
  updateTargetSpeed();   // 3. Zielgeschwindigkeit aus vX bestimmen
  updateRamp();          // 4. sanft beschleunigen / bremsen

  stepperX.setSpeed(g_currentSpeed);   // 5. Motor bewegen
  stepperX.runSpeed();
}
