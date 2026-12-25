/*
 * Fokussteuerung.ino
 * ------------------------------------------------------------
 * Arduino Nano ESP32 – Gateway zum Raspberry Pi + eigene Motorsteuerung
 * Core: esp32 2.0.18-arduino.5 (ESP-IDF 4.4)
 * Libraries: AccelStepper, ArduinoJson 7
 *
 * Funktion:
 *  - empfängt JSON-Befehle vom Raspi über USB-Serial (eine Zeile = ein Befehl)
 *  - führt Befehle für die Fokussteuerung selbst aus
 *  - leitet Befehle für die Ausrichtungssteuerung per ESP-NOW weiter
 *  - empfängt Joystick-Befehle per ESP-NOW
 *  - sammelt die Statusdaten beider Steuerungen und meldet sie dem Raspi
 *
 * Kein WLAN-Router, kein OTA: Alle Geräte funken fest auf
 * SYSTEM_WIFI_CHANNEL. Updates erfolgen per USB.
 */

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <ArduinoJson.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <AsterixConfig.h>
#include <MotionEngine.h>

// Debug-Zähler alle 5 s als JSON {"type":"debug",...} senden (false = aus)
#define DEBUG_AUSGABE false


// ============================================================
//  Achsen und Bewegungssteuerung
// ============================================================

AxisRuntime achseX(FOCUS_X_STEP_PIN, FOCUS_X_DIR_PIN, FOCUS_X_ENABLED,
                   FOCUS_X_MAX_SPEED, FOCUS_X_ACCEL);

AxisRuntime achseY(FOCUS_Y_STEP_PIN, FOCUS_Y_DIR_PIN, FOCUS_Y_ENABLED,
                   FOCUS_Y_MAX_SPEED, FOCUS_Y_ACCEL);

AxisRuntime achseZ(FOCUS_Z_STEP_PIN, FOCUS_Z_DIR_PIN, FOCUS_Z_ENABLED,
                   FOCUS_Z_MAX_SPEED, FOCUS_Z_ACCEL);

MotionEngine motion(achseX, achseY, achseZ);

uint8_t MotionEngine::controllerTarget() { return DST_FOCUS; }
uint8_t MotionEngine::controllerSource() { return SRC_RASPI; }


// ============================================================
//  Globale Variablen
// ============================================================

static bool debugMode = false;

// Warteschlange: ESP-NOW-Callback -> loop()
static QueueHandle_t empfangsQueue = nullptr;

static uint32_t laufendeNummer   = 1;   // Sequenznummer für Nachrichten
static uint32_t letzteStatusZeit = 0;
static bool     warInBewegung    = false;

// Letzter Status der Ausrichtungssteuerung
static EspNowMessage ausrichtungStatus      = {};
static bool          ausrichtungStatusGueltig = false;
static uint32_t      ausrichtungStatusZeit  = 0;

// Empfangspuffer für eine Zeile vom Raspi
static char   zeilenPuffer[SERIAL_LINE_MAX];
static size_t zeilenLaenge     = 0;
static bool   zeileVerwerfen   = false;   // Zeile war zu lang

// Sendepuffer für eine Zeile an den Raspi
static char   sendePuffer[640];
static size_t sendeLaenge  = 0;
static size_t sendeOffset  = 0;

// Debug-Zähler (volatile: werden in Callbacks verändert)
static volatile uint32_t anzahlEmpfangen     = 0;
static volatile uint32_t anzahlFalscheLaenge = 0;
static volatile uint32_t anzahlSendeFehler   = 0;


// ============================================================
//  Serielle Ausgabe an den Raspi (nicht blockierend)
// ============================================================

// Legt eine Zeile in den Sendepuffer.
// Ist der Puffer noch belegt, darf nur eine neue Statusmeldung
// eine noch nicht begonnene alte Statusmeldung ersetzen.
void zeileAnRaspiVormerken(const char *text, size_t laenge) {
  if (laenge + 1 > sizeof(sendePuffer)) return;   // zu lang

  bool pufferBelegt = (sendeOffset < sendeLaenge);
  if (pufferBelegt) {
    bool nochNichtBegonnen = (sendeOffset == 0);
    bool istStatus = (laenge >= 15 &&
                      memcmp(text, "{\"type\":\"status\"", 15) == 0);
    if (!(nochNichtBegonnen && istStatus)) return;  // verwerfen
  }

  memcpy(sendePuffer, text, laenge);
  sendePuffer[laenge] = '\n';
  sendeLaenge = laenge + 1;
  sendeOffset = 0;
}

// Schreibt so viel vom Sendepuffer, wie gerade hineinpasst.
void serielleAusgabeBedienen() {
  if (sendeOffset >= sendeLaenge) return;   // nichts zu tun

  int platz = Serial.availableForWrite();
  if (platz <= 0) return;

  size_t rest = sendeLaenge - sendeOffset;
  if (rest > (size_t)platz) rest = (size_t)platz;

  sendeOffset += Serial.write((const uint8_t *)sendePuffer + sendeOffset, rest);

  if (sendeOffset >= sendeLaenge) {
    sendeOffset = 0;
    sendeLaenge = 0;
  }
}

void fehlerAnRaspi(const char *grund) {
  JsonDocument doc;
  doc["type"]  = "error";
  doc["error"] = grund;

  char text[160];
  size_t n = serializeJson(doc, text, sizeof(text));
  if (n > 0) zeileAnRaspiVormerken(text, n);
}


// ============================================================
//  ESP-NOW
// ============================================================

// Callback beim Empfang: nur prüfen und in die Queue kopieren.
// Die eigentliche Verarbeitung passiert in loop().
void beiEspNowEmpfang(const uint8_t *mac, const uint8_t *daten, int laenge) {
  (void)mac;
  if (laenge != (int)sizeof(EspNowMessage)) {
    anzahlFalscheLaenge++;
    return;
  }
  anzahlEmpfangen++;

  EspNowMessage nachricht;
  memcpy(&nachricht, daten, sizeof(nachricht));
  if (empfangsQueue != nullptr) {
    xQueueSend(empfangsQueue, &nachricht, 0);
  }
}

// Callback nach dem Senden: Hat der Empfänger bestätigt?
void beiEspNowGesendet(const uint8_t *mac, esp_now_send_status_t status) {
  (void)mac;
  if (status != ESP_NOW_SEND_SUCCESS) anzahlSendeFehler++;
}

void partnerHinzufuegen(const uint8_t *mac) {
  if (esp_now_is_peer_exist(mac)) return;

  esp_now_peer_info_t partner = {};
  memcpy(partner.peer_addr, mac, 6);
  partner.channel = 0;        // 0 = aktueller Kanal (SYSTEM_WIFI_CHANNEL)
  partner.encrypt = false;
  esp_now_add_peer(&partner);
}

bool anAusrichtungSenden(const EspNowMessage &nachricht) {
  partnerHinzufuegen(MAC_ALIGN);
  return esp_now_send(MAC_ALIGN, (const uint8_t *)&nachricht,
                      sizeof(nachricht)) == ESP_OK;
}

// Funk starten: nur Station-Modus, KEINE Router-Verbindung,
// Kanal fest einstellen.
void funkStarten() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  WiFi.setSleep(false);
  esp_wifi_set_channel(SYSTEM_WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);

  if (esp_now_init() != ESP_OK) {
    fehlerAnRaspi("esp_now_init fehlgeschlagen");
    return;
  }

  empfangsQueue = xQueueCreate(ESP_NOW_QUEUE_DEPTH, sizeof(EspNowMessage));
  esp_now_register_recv_cb(beiEspNowEmpfang);
  esp_now_register_send_cb(beiEspNowGesendet);

  partnerHinzufuegen(MAC_ALIGN);
  partnerHinzufuegen(MAC_JOYSTICK);
}


// ============================================================
//  Statusmeldung an den Raspi
// ============================================================

// Schreibt Position und Geschwindigkeit einer Achse ins JSON-Objekt.
void achseEintragen(JsonObject ziel, const char *name,
                    const EspNowMessage &m, int achse) {
  JsonObject a = ziel[name].to<JsonObject>();
  if (achse == 0)      { a["pos"] = m.posX; a["speed"] = m.speedX; }
  else if (achse == 1) { a["pos"] = m.posY; a["speed"] = m.speedY; }
  else                 { a["pos"] = m.posZ; a["speed"] = m.speedZ; }
}

// Kombinierter Status: eigene Achsen + zuletzt bekannte Ausrichtung
void statusAnRaspi() {
  JsonDocument doc;
  doc["type"] = "status";

  // --- Fokussteuerung (eigene Daten) ---
  EspNowMessage fokus = motion.status(DST_FOCUS, laufendeNummer++);
  JsonObject fo = doc["focus"].to<JsonObject>();
  if (FOCUS_X_ENABLED) achseEintragen(fo, "x", fokus, 0);
  if (FOCUS_Y_ENABLED) achseEintragen(fo, "y", fokus, 1);
  if (FOCUS_Z_ENABLED) achseEintragen(fo, "z", fokus, 2);
  fo["moving"] = fokus.moving;
  fo["mode"]   = fokus.mode;

  // --- Ausrichtungssteuerung (letzte empfangene Daten) ---
  JsonObject al = doc["align"].to<JsonObject>();
  if (ausrichtungStatusGueltig) {
    if (ausrichtungStatus.flags & AXIS_X) achseEintragen(al, "x", ausrichtungStatus, 0);
    if (ausrichtungStatus.flags & AXIS_Y) achseEintragen(al, "y", ausrichtungStatus, 1);
    if (ausrichtungStatus.flags & AXIS_Z) achseEintragen(al, "z", ausrichtungStatus, 2);
    al["moving"] = ausrichtungStatus.moving;
    al["mode"]   = ausrichtungStatus.mode;
    al["age_ms"] = (uint32_t)(millis() - ausrichtungStatusZeit);  // Alter der Daten
  } else {
    al["moving"] = false;
    al["mode"]   = MODE_IDLE;
    al["age_ms"] = -1;          // noch nie Daten empfangen
  }

  char text[640];
  size_t n = serializeJson(doc, text, sizeof(text));
  if (n > 0) zeileAnRaspiVormerken(text, n);
}


// ============================================================
//  Empfangene ESP-NOW-Nachrichten verarbeiten
// ============================================================

void espNowNachrichtenVerarbeiten() {
  if (empfangsQueue == nullptr) return;

  EspNowMessage m;
  while (xQueueReceive(empfangsQueue, &m, 0) == pdTRUE) {

    bool istAusrichtungsStatus = (m.type   == MSG_STATUS &&
                                  m.source == SRC_RASPI  &&
                                  m.target == DST_ALIGN);
    bool istBefehlFuerMich     = (m.target == DST_FOCUS &&
                                  m.type   != MSG_STATUS);

    if (istAusrichtungsStatus) {
      ausrichtungStatus        = m;
      ausrichtungStatusZeit    = millis();
      ausrichtungStatusGueltig = true;
      // Bewegt sich die Ausrichtung, sofort kombinierten Status senden
      if (m.moving) statusAnRaspi();
    }
    else if (istBefehlFuerMich) {
      motion.accept(m, millis());      // z.B. Joystick
    }
  }
}


// ============================================================
//  JSON-Befehle vom Raspi auswerten
// ============================================================

// Liest eine Ganzzahl und prüft den erlaubten Bereich.
bool ganzzahlLesen(JsonVariantConst wert, int32_t &ergebnis,
                   int32_t minimum, int32_t maximum) {
  if (wert.isNull()) return false;
  if (!(wert.is<int64_t>() || wert.is<int32_t>())) return false;

  int64_t zahl = wert.as<int64_t>();
  if (zahl < minimum || zahl > maximum) return false;

  ergebnis = (int32_t)zahl;
  return true;
}

// Befehl "adjust": genau eine Achse, Feld "steps"
bool adjustFelderLesen(JsonObjectConst root, EspNowMessage &m) {
  const char *achse = root["axis"] | "";
  int32_t schritte;
  if (!ganzzahlLesen(root["steps"], schritte, -1000, 1000)) return false;

  if (!strcmp(achse, "x")) { m.flags = AXIS_X; m.x = schritte; return true; }
  if (!strcmp(achse, "y")) { m.flags = AXIS_Y; m.y = schritte; return true; }
  if (!strcmp(achse, "z")) { m.flags = AXIS_Z; m.z = schritte; return true; }
  return false;
}

// Andere Befehle: beliebige Achsen "x", "y", "z"
bool achsFelderLesen(JsonObjectConst root, EspNowMessage &m) {
  const char *namen[3] = { "x", "y", "z" };
  int32_t    *werte[3] = { &m.x, &m.y, &m.z };

  // runspeed: -512..+512, sonst Positionen bis ±1.000.000
  int32_t minimum = (m.type == MSG_RUN_SPEED) ? -512 : -1000000;
  int32_t maximum = (m.type == MSG_RUN_SPEED) ?  512 :  1000000;

  bool mindestensEine = false;
  for (int i = 0; i < 3; i++) {
    if (root[namen[i]].isNull()) continue;     // Achse nicht angegeben

    int32_t zahl;
    if (!ganzzahlLesen(root[namen[i]], zahl, minimum, maximum)) return false;

    m.flags |= (1 << i);
    *werte[i] = zahl;
    mindestensEine = true;
  }
  return mindestensEine;
}

void raspiBefehlAusfuehren(char *zeile) {
  JsonDocument doc;
  if (deserializeJson(doc, zeile)) {
    fehlerAnRaspi("ungueltiges JSON");
    return;
  }
  JsonObjectConst root = doc.as<JsonObjectConst>();
  const char *befehl = root["cmd"] | "";

  // Statusabfrage
  if (!strcmp(befehl, "status")) {
    statusAnRaspi();
    return;
  }

  // Debug-Modus umschalten.
  if (!strcmp(befehl, "debug")) {
    const char *enable = root["enable"] | "0";
    debugMode = (strcmp(enable, "1") == 0);
    return;
  }

  // Quelle prüfen
  const char *quelle = root["src"] | "raspi";
  if (strcmp(quelle, "raspi") != 0) {
    fehlerAnRaspi("src muss raspi sein");
    return;
  }

  // Ziel bestimmen
  const char *ziel = root["to"] | "focus";
  uint8_t zielAdresse;
  if      (!strcmp(ziel, "focus")) zielAdresse = DST_FOCUS;
  else if (!strcmp(ziel, "align")) zielAdresse = DST_ALIGN;
  else {
    fehlerAnRaspi("to muss focus oder align sein");
    return;
  }

  // Nachricht aufbauen
  EspNowMessage m = {};
  m.source   = SRC_RASPI;
  m.target   = zielAdresse;
  m.sequence = laufendeNummer++;

  if      (!strcmp(befehl, "runspeed")) m.type = MSG_RUN_SPEED;
  else if (!strcmp(befehl, "goto"))     m.type = MSG_GOTO;
  else if (!strcmp(befehl, "adjust"))   m.type = MSG_ADJUST;
  else if (!strcmp(befehl, "setpos"))   m.type = MSG_SET_POSITION;
  else {
    char grund[100];
    snprintf(grund, sizeof(grund), "unbekannter cmd: %s", zeile);
    fehlerAnRaspi(grund);
    return;
  }

  bool gueltig = (m.type == MSG_ADJUST) ? adjustFelderLesen(root, m)
                                        : achsFelderLesen(root, m);
  if (!gueltig) {
    fehlerAnRaspi("Achsenwert fehlt oder ausserhalb des erlaubten Bereichs");
    return;
  }

  // Ausführen oder weiterleiten
  if (zielAdresse == DST_FOCUS) {
    if (!motion.accept(m, millis())) {
      fehlerAnRaspi("Befehl wegen Motion-Lock/Status abgelehnt");
    }
  } else {
    if (!anAusrichtungSenden(m)) {
      fehlerAnRaspi("ESP-NOW Senden fehlgeschlagen");
    }
  }
}

// Liest Zeichen für Zeichen (ohne Warten) bis zum Zeilenende.
void serielleEingabeBedienen() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();

    if (c == '\r') continue;                 // Windows-Zeilenende ignorieren

    if (c == '\n') {                         // Zeile komplett
      if (!zeileVerwerfen && zeilenLaenge > 0) {
        zeilenPuffer[zeilenLaenge] = '\0';
        raspiBefehlAusfuehren(zeilenPuffer);
      }
      zeilenLaenge   = 0;
      zeileVerwerfen = false;
      continue;
    }

    if (zeileVerwerfen) continue;

    if (zeilenLaenge >= sizeof(zeilenPuffer) - 1) {   // zu lang
      zeilenLaenge   = 0;
      zeileVerwerfen = true;
      continue;
    }
    zeilenPuffer[zeilenLaenge++] = c;
  }
}


// ============================================================
//  Debug
// ============================================================

void debugAusgabe(uint32_t jetzt) {
  static uint32_t letzteDebugZeit = 0;
  if (jetzt - letzteDebugZeit < 5000) return;
  letzteDebugZeit = jetzt;

  uint8_t kanal; wifi_second_chan_t kanal2;
  esp_wifi_get_channel(&kanal, &kanal2);

  JsonDocument doc;
  doc["type"]          = "debug";
  doc["kanal"]         = kanal;
  doc["empfangen"]     = anzahlEmpfangen;
  doc["falsche_laenge"]= anzahlFalscheLaenge;
  doc["sendefehler"]   = anzahlSendeFehler;

  char text[160];
  size_t n = serializeJson(doc, text, sizeof(text));
  if (n > 0) zeileAnRaspiVormerken(text, n);
}


// ============================================================
//  setup() und loop()
// ============================================================

void setup() {
  Serial.begin(115200);
  motion.begin(FOCUS_ENABLE_PIN);
  funkStarten();
}

void loop() {

  // 1. Kommunikation
  serielleEingabeBedienen();
  serielleAusgabeBedienen();
  espNowNachrichtenVerarbeiten();

  uint32_t jetzt = millis();
  // 2. Motoren bewegen
  motion.tick(jetzt);

  // 3. Status: Bewegt sich irgendeine der beiden Steuerungen?
  bool alignFrisch = ausrichtungStatusGueltig && (uint32_t)(jetzt - ausrichtungStatusZeit) < 3 * STATUS_INTERVAL_MS;
  bool inBewegung  = motion.moving() || (alignFrisch && ausrichtungStatus.moving);

  if (inBewegung && (jetzt - letzteStatusZeit >= STATUS_INTERVAL_MS)) {
    letzteStatusZeit = jetzt;
    statusAnRaspi();
  }
  if (warInBewegung && !inBewegung) {
    statusAnRaspi();                 // Abschlussmeldung nach Stillstand
  }
  warInBewegung = inBewegung;

  // 4. Debug
  if (debugMode) debugAusgabe(jetzt);

  yield();
}
