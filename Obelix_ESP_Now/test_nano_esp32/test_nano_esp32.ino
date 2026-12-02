#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

// ---------- Datenformat ----------
struct __attribute__((packed)) Daten
{
  uint8_t Id;
  int16_t vX;
  int16_t vY;
  int16_t vZ;
};

// Beide ESP32 müssen denselben Kanal verwenden.
// Falls kein WLAN-Netzwerk beteiligt ist, müssen beide Geräte
// passend auf denselben Kanal eingestellt sein.
const uint8_t WIFI_CHANNEL = 1;
// Alle drei Boards müssen denselben WLAN-Kanal verwenden.
constexpr uint8_t ESPNOW_CHANNEL = WIFI_CHANNEL;

constexpr uint32_t TIMEOUT_MS = 650;

Daten empfangeneDaten = {1, 0, 0, 0};
portMUX_TYPE datenMux = portMUX_INITIALIZER_UNLOCKED;

bool neueDaten = false;
bool paketEmpfangen = false;
uint32_t letzterEmpfangMs = 0;

// Wandelt -512 ... +512 linear in 0 ... 255 um.
uint8_t wertZuHelligkeit(int16_t wert) {
  wert = constrain(wert, -512, 512);
  return (uint32_t)(wert + 512) * 255 / 1024;
}

// Empfangs-Callback für aktuelle Arduino-ESP32-Core-Versionen
void beiEmpfang(const uint8_t *mac,
                const uint8_t *daten,
                int laenge) {
  Serial.print("D ");
  Serial.print(laenge);
  Serial.print(" -> ");
  Serial.println(sizeof(Daten));
  if (laenge != sizeof(Daten)) {
    return;
  }

  Daten temp;
  memcpy(&temp, daten, sizeof(temp));

  portENTER_CRITICAL(&datenMux);
  empfangeneDaten = temp;
  neueDaten = true;
  paketEmpfangen = true;
  letzterEmpfangMs = millis();
  portEXIT_CRITICAL(&datenMux);
}

void rgbAusschalten() {
  // Die RGB-LED des Nano ESP32 ist aktiv LOW.
  analogWrite(LED_RED,   255);
  analogWrite(LED_GREEN, 255);
  analogWrite(LED_BLUE,  255);
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println("Starte ...");
  
  pinMode(LED_RED, OUTPUT);
  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_BLUE, OUTPUT);

  rgbAusschalten();  // LED bleibt zunächst aus
  
  WiFi.mode(WIFI_STA);
  delay(500);
  Serial.print("Sender-MAC: ");
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW-Initialisierung fehlgeschlagen");
    return;
  }

  // ESP-NOW-Kanal festlegen
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  esp_now_register_recv_cb(beiEmpfang);

  Serial.println("Warte auf ESP-NOW-Daten ...");
}

void loop() {
  Daten aktuell;
  bool datenVorhanden;
  bool schonEinPaketEmpfangen;
  uint32_t empfangszeitpunkt;

  // Empfangsdaten sicher aus dem Callback übernehmen
  portENTER_CRITICAL(&datenMux);
  datenVorhanden = neueDaten;
  if (datenVorhanden) {
    aktuell = empfangeneDaten;
    neueDaten = false;
  }
  schonEinPaketEmpfangen = paketEmpfangen;
  empfangszeitpunkt = letzterEmpfangMs;
  portEXIT_CRITICAL(&datenMux);

  if (datenVorhanden) {
    uint8_t rot   = wertZuHelligkeit(aktuell.vX);
    uint8_t gruen = wertZuHelligkeit(aktuell.vY);
    uint8_t blau  = wertZuHelligkeit(aktuell.vZ);

    // Aktiv-LOW-LED: PWM-Werte für die tatsächlichen Pins umkehren.
    analogWrite(LED_RED,   255 - rot);
    analogWrite(LED_GREEN, 255 - gruen);
    analogWrite(LED_BLUE,  255 - blau);

    Serial.printf("vX=%d vY=%d vZ=%d  ->  R=%u G=%u B=%u\n",
                  aktuell.vX, aktuell.vY, aktuell.vZ,
                  rot, gruen, blau);
  }

  // millis()-Differenz funktioniert auch beim Überlauf des Zählers.
  if (!schonEinPaketEmpfangen ||
      (uint32_t)(millis() - empfangszeitpunkt) > TIMEOUT_MS) {
    rgbAusschalten();
  }
}
