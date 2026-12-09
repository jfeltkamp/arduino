/*
 * SystemConfig.h — gemeinsame, projektspezifische Konfiguration
 * Für Arduino Nano ESP32 und esp32 core 2.0.18-arduino.5 (ESP-IDF 4.4).
 *
 * Installation: Diese Datei nach <Sketchbook>/libraries/SystemConfig/SystemConfig.h
 * kopieren. Zusätzlich liegt je eine Kopie direkt in beiden Sketch-Ordnern.
 * Arduino bevorzugt bei #include "SystemConfig.h" die lokale Kopie.
 */
#pragma once
#include <Arduino.h>
#include <stdint.h>

// WLAN/OTA: Zugangsdaten eintragen. OTA funktioniert nur bei erreichbarem WLAN.
#define SYSTEM_WIFI_SSID       "MY_WIFI"
#define SYSTEM_WIFI_PASSWORD   "MY_WIFI_PWD"
#define FOCUS_OTA_HOSTNAME     "fokusctrl"
#define ALIGN_OTA_HOSTNAME     "alignctrl"
#define OTA_PASSWORD           "MY_OTA_PWD"

// ESP-NOW und WLAN teilen sich das 2,4-GHz-Funkteil. Beide Nano-Controller
// müssen auf demselben Kanal sein. Bei Verbindung zum Access Point wird dessen
// Kanal verwendet (WIFI_STA + esp_wifi_get_channel). Ohne AP dient dieser Kanal
// als Fallback. Den AP-Kanal möglichst fest einstellen; dynamischer Kanalwechsel
// kann ESP-NOW unterbrechen. Ein Joystick muss den gleichen Kanal benutzen.
#define SYSTEM_WIFI_CHANNEL    6

// Dummy-Adressen ersetzen: MAC per Serial/ESP.getEfuseMac oder WiFi.macAddress()
// auslesen; eindeutige, echte Station-MACs der Geräte eintragen.
static const uint8_t MAC_FOCUS[6]    = {0x24,0x6F,0x28,0x00,0x00,0x01};
static const uint8_t MAC_ALIGN[6]    = {0x24,0x6F,0x28,0x00,0x00,0x02};
static const uint8_t MAC_JOYSTICK[6] = {0x24,0x6F,0x28,0x00,0x00,0x03};

// Achsen pro Gerät individuell aktivieren. Deaktivierte Achsen werden weder
// bewegt noch in Statusmeldungen ausgegeben.
#define FOCUS_X_ENABLED true
#define FOCUS_Y_ENABLED true
#define FOCUS_Z_ENABLED true

#define ALIGN_X_ENABLED true
#define ALIGN_Y_ENABLED true
#define ALIGN_Z_ENABLED true

// Maximalgeschwindigkeit in Steps/s, Beschleunigung in Steps/s^2.
// Werte sind konservative Startwerte und müssen an Mechanik/Treiber angepasst werden.
#define FOCUS_X_MAX_SPEED 1200.0f
#define FOCUS_Y_MAX_SPEED 1200.0f
#define FOCUS_Z_MAX_SPEED 1200.0f
#define FOCUS_X_ACCEL     600.0f
#define FOCUS_Y_ACCEL     600.0f
#define FOCUS_Z_ACCEL     600.0f

#define ALIGN_X_MAX_SPEED 800.0f
#define ALIGN_Y_MAX_SPEED 800.0f
#define ALIGN_Z_MAX_SPEED 800.0f
#define ALIGN_X_ACCEL     400.0f
#define ALIGN_Y_ACCEL     400.0f
#define ALIGN_Z_ACCEL     400.0f

// CNC Shield V4 übliche Belegung: Step X/Y/Z = D2/D3/D4, Dir = D5/D6/D7,
// Enable gemeinsam D8 (active LOW). Bei Bedarf je Controller ändern.
#define FOCUS_X_STEP_PIN D2
#define FOCUS_X_DIR_PIN  D5
#define FOCUS_Y_STEP_PIN D3
#define FOCUS_Y_DIR_PIN  D6
#define FOCUS_Z_STEP_PIN D4
#define FOCUS_Z_DIR_PIN  D7
#define FOCUS_ENABLE_PIN D8

#define ALIGN_X_STEP_PIN D2
#define ALIGN_X_DIR_PIN  D5
#define ALIGN_Y_STEP_PIN D3
#define ALIGN_Y_DIR_PIN  D6
#define ALIGN_Z_STEP_PIN D4
#define ALIGN_Z_DIR_PIN  D7
#define ALIGN_ENABLE_PIN D8

#define RUNSPEED_TIMEOUT_MS 3000UL
#define STATUS_INTERVAL_MS  1000UL
#define SERIAL_LINE_MAX     384
#define ESP_NOW_QUEUE_DEPTH 8

// Feste, gepackte ESP-NOW-Nachricht (46 Bytes, little-endian ESP32).
// flags bit 0/1/2 = X/Y/Z gesetzt; reservierte Bits müssen 0 sein.
enum MessageType : uint8_t { MSG_RUN_SPEED=1, MSG_GOTO=2, MSG_ADJUST=3,
                             MSG_SET_POSITION=4, MSG_STATUS=5 };
enum SourceId : uint8_t { SRC_JOYSTICK=1, SRC_RASPI=2 };
enum TargetId : uint8_t { DST_FOCUS=1, DST_ALIGN=2 };
enum MotionMode : uint8_t { MODE_IDLE=0, MODE_RUNSPEED=1, MODE_GOTO=2, MODE_ADJUST=3 };
enum AxisFlag : uint8_t { AXIS_X=1, AXIS_Y=2, AXIS_Z=4 };
struct __attribute__((packed)) EspNowMessage {
  uint8_t type;       // MessageType
  uint8_t source;     // SourceId: Joystick oder Raspi
  uint8_t target;     // TargetId; bei STATUS ist Empfängercontroller-Ziel
  uint8_t flags;      // AxisFlag; Status: enabled-axis bitmask
  uint32_t sequence;  // frei laufender Senderzähler (Diagnose; keine Quittung)
  int32_t x;          // RUN_SPEED: -512..512; GOTO/ADJUST/SETPOS: signed Steps
  int32_t y;
  int32_t z;
  int32_t posX;       // STATUS: aktuelle Position in Steps
  int32_t posY;
  int32_t posZ;
  int32_t speedX;     // STATUS: angeforderte Geschwindigkeit in Steps/s (gerundet)
  int32_t speedY;
  int32_t speedZ;
  uint8_t mode;       // MotionMode (STATUS)
  uint8_t moving;     // 0/1 (STATUS)
};
static_assert(sizeof(EspNowMessage)==46, "ESP-NOW-Struktur unerwartete Groesse");
