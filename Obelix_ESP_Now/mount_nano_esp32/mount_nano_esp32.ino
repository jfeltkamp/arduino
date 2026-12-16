/*
 * Ausrichtungssteuerung.ino
 * ------------------------------------------------------------
 * Arduino Nano ESP32 – eigenständige Motorsteuerung über ESP-NOW
 * Core: esp32 2.0.18-arduino.5 (ESP-IDF 4.4), Library: AccelStepper
 *
 * Funktion:
 *  - empfängt Bewegungsbefehle per ESP-NOW (vom Joystick oder von der
 *    Fokussteuerung, die Raspi-Befehle weiterleitet)
 *  - steuert drei Schrittmotor-Achsen (X, Y, Z)
 *  - meldet ihren Status per ESP-NOW an die Fokussteuerung
 *
 * Kein WLAN-Router, kein OTA: Alle Geräte funken fest auf
 * SYSTEM_WIFI_CHANNEL. Updates erfolgen per USB.
 */

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <AsterixConfig.h>
#include <MotionEngine.h>

// Debug-Ausgaben auf dem seriellen Monitor (false = aus)
#define DEBUG_AUSGABE false


// ============================================================
//  Achsen und Bewegungssteuerung
// ============================================================

AxisRuntime achseX(ALIGN_X_STEP_PIN, ALIGN_X_DIR_PIN, ALIGN_X_ENABLED,
                   ALIGN_X_MAX_SPEED, ALIGN_X_ACCEL);

AxisRuntime achseY(ALIGN_Y_STEP_PIN, ALIGN_Y_DIR_PIN, ALIGN_Y_ENABLED,
                   ALIGN_Y_MAX_SPEED, ALIGN_Y_ACCEL);

AxisRuntime achseZ(ALIGN_Z_STEP_PIN, ALIGN_Z_DIR_PIN, ALIGN_Z_ENABLED,
                   ALIGN_Z_MAX_SPEED, ALIGN_Z_ACCEL);

MotionEngine motion(achseX, achseY, achseZ);

// Diese beiden Funktionen verlangt MotionEngine: Sie legen fest,
// welche Adresse dieses Gerät hat und wer der "Raspi-Weg" ist.
uint8_t MotionEngine::controllerTarget() { return DST_ALIGN; }
uint8_t MotionEngine::controllerSource() { return SRC_RASPI; }


// ============================================================
//  Globale Variablen
// ============================================================

// Warteschlange: Der Empfangs-Callback läuft im WLAN-Task und
// darf nicht lange arbeiten. Er legt Nachrichten nur hier ab,
// verarbeitet werden sie in loop().
static QueueHandle_t empfangsQueue = nullptr;

static uint32_t laufendeNummer   = 1;      // Sequenznummer für Statusmeldungen
static uint32_t letzteStatusZeit = 0;      // Zeitpunkt der letzten Statusmeldung
static bool     warInBewegung    = false;  // Bewegungszustand im letzten Durchlauf

// Zähler für die Fehlersuche
static volatile uint32_t anzahlEmpfangen  = 0;
static volatile uint32_t anzahlFalscheLaenge = 0;
static volatile uint32_t anzahlSendeFehler = 0;


// ============================================================
//  Hilfsfunktion: MAC-Adresse lesbar ausgeben
// ============================================================

void druckeMac(const uint8_t *mac) {
  Serial.printf("%02X:%02X:%02X:%02X:%02X:%02X",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}


// ============================================================
//  ESP-NOW: Empfangen
// ============================================================

// Wird automatisch aufgerufen, sobald ein ESP-NOW-Paket eintrifft.
void beiEmpfang(const uint8_t *absenderMac, const uint8_t *daten, int laenge) {
  (void)absenderMac;

  // Nur Pakete mit genau der richtigen Größe (46 Byte) annehmen
  if (laenge != (int)sizeof(EspNowMessage)) {
    anzahlFalscheLaenge++;
    return;
  }

  EspNowMessage nachricht;
  memcpy(&nachricht, daten, sizeof(nachricht));

  if (empfangsQueue != nullptr) {
    xQueueSend(empfangsQueue, &nachricht, 0);   // 0 = nicht warten
  }
  anzahlEmpfangen++;
}


// ============================================================
//  ESP-NOW: Senden
// ============================================================

// Wird nach jedem Sendeversuch aufgerufen und meldet, ob der
// Empfänger das Paket bestätigt hat.
void beiGesendet(const uint8_t *empfaengerMac, esp_now_send_status_t status) {
  (void)empfaengerMac;
  if (status != ESP_NOW_SEND_SUCCESS) {
    anzahlSendeFehler++;
  }
}

// Schickt den aktuellen Status an die Fokussteuerung.
bool sendeStatus() {
  EspNowMessage nachricht = motion.status(DST_ALIGN, laufendeNummer++);

  esp_err_t ergebnis = esp_now_send(MAC_FOCUS,
                                    (const uint8_t *)&nachricht,
                                    sizeof(nachricht));
  return ergebnis == ESP_OK;
}


// ============================================================
//  ESP-NOW einrichten
// ============================================================

bool starteEspNow() {
  // 1. WLAN nur als "Station" einschalten, aber mit keinem Router verbinden
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  WiFi.setSleep(false);   // kein Stromsparmodus -> keine verpassten Pakete

  // 2. Funkkanal fest einstellen (muss bei allen Geräten gleich sein)
  esp_wifi_set_channel(SYSTEM_WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);

  // 3. ESP-NOW starten
  esp_err_t ergebnis = esp_now_init();
  if (DEBUG_AUSGABE) {
    Serial.printf("esp_now_init      : %s\n", esp_err_to_name(ergebnis));
  }
  if (ergebnis != ESP_OK) {
    return false;
  }

  // 4. Warteschlange und Callbacks anmelden
  empfangsQueue = xQueueCreate(ESP_NOW_QUEUE_DEPTH, sizeof(EspNowMessage));
  esp_now_register_recv_cb(beiEmpfang);
  esp_now_register_send_cb(beiGesendet);

  // 5. Fokussteuerung als Gegenstelle (Peer) eintragen
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, MAC_FOCUS, 6);
  peer.channel = SYSTEM_WIFI_CHANNEL;
  peer.ifidx   = WIFI_IF_STA;
  peer.encrypt = false;

  ergebnis = esp_now_add_peer(&peer);
  if (DEBUG_AUSGABE) {
    Serial.printf("esp_now_add_peer  : %s\n", esp_err_to_name(ergebnis));
  }
  return ergebnis == ESP_OK;
}


// ============================================================
//  setup()
// ============================================================

void setup() {
  Serial.begin(115200);
  delay(2000);   // Zeit, um den seriellen Monitor zu öffnen

  // Motoren vorbereiten (Enable-Pin, AccelStepper)
  motion.begin(ALIGN_ENABLE_PIN);

  bool espNowOk = starteEspNow();

  if (DEBUG_AUSGABE) {
    uint8_t kanal;
    wifi_second_chan_t nebenkanal;
    esp_wifi_get_channel(&kanal, &nebenkanal);

    Serial.println("---- Ausrichtungssteuerung ----");
    Serial.printf("Eigene MAC        : %s\n", WiFi.macAddress().c_str());
    Serial.print ("Partner (Fokus)   : "); druckeMac(MAC_FOCUS); Serial.println();
    Serial.printf("Kanal             : %u (erwartet %u)\n", kanal, SYSTEM_WIFI_CHANNEL);
    Serial.printf("ESP-NOW bereit    : %s\n", espNowOk ? "ja" : "NEIN");
  }
}


// ============================================================
//  loop()
// ============================================================

void loop() {
  uint32_t jetzt = millis();

  // 1. Empfangene Nachrichten verarbeiten
  EspNowMessage nachricht;
  while (empfangsQueue != nullptr &&
         xQueueReceive(empfangsQueue, &nachricht, 0) == pdTRUE) {

    bool istFuerMich    = (nachricht.target == DST_ALIGN);
    bool istKeinStatus  = (nachricht.type   != MSG_STATUS);

    if (istFuerMich && istKeinStatus) {
      motion.accept(nachricht, jetzt);
    }
  }

  jetzt = millis();

  // 2. Motoren bewegen (Rampen, Timeout nach 3 s ohne Befehl usw.)
  motion.tick(jetzt);

  // 3. Status melden: während der Bewegung regelmäßig,
  //    zusätzlich einmal direkt nach dem Stillstand
  bool inBewegung = motion.moving();

  if (inBewegung && (jetzt - letzteStatusZeit >= STATUS_INTERVAL_MS)) {
    letzteStatusZeit = jetzt;
    sendeStatus();
  }

  if (warInBewegung && !inBewegung) {
    sendeStatus();
  }
  warInBewegung = inBewegung;

  // 4. Debug: alle 5 Sekunden Zähler ausgeben
  if (DEBUG_AUSGABE) {
    static uint32_t letzteDebugZeit = 0;
    if (jetzt - letzteDebugZeit >= 5000) {
      letzteDebugZeit = jetzt;
      Serial.printf("Empfangen: %lu | falsche Länge: %lu | Sendefehler: %lu\n",
                    (unsigned long)anzahlEmpfangen,
                    (unsigned long)anzahlFalscheLaenge,
                    (unsigned long)anzahlSendeFehler);
    }
  }

  yield();
}

