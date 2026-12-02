#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <AccelStepper.h>
#include <math.h>
#include <string.h>

// CNC Shield V4 (typische Keyestudio-Belegung)
constexpr uint8_t X_STEP_PIN = D2;
constexpr uint8_t X_DIR_PIN  = D5;
constexpr uint8_t Y_STEP_PIN = D3;
constexpr uint8_t Y_DIR_PIN  = D6;
constexpr uint8_t ENABLE_PIN = D8;  // üblicherweise LOW = Treiber aktiv

constexpr long  STEPS_PER_REV = 80000L;
constexpr long  HALF_REV      = STEPS_PER_REV / 2;
constexpr float MAX_SPEED     = 1000.0f;  // Schritte/s
constexpr float ACCELERATION  = 1000.0f;  // Schritte/s²
constexpr int   JOYSTICK_DEADZONE = 12;

constexpr uint32_t JOYSTICK_TIMEOUT_MS = 1000;
constexpr uint32_t REPORT_INTERVAL_MS   = 1000;

// MAC-Adressen der Sender
const uint8_t CONTROL_MAC[6] = {0xBB, 0xBB, 0xBB, 0xBB, 0xBB, 0xBB};
// 28:56:2F:49:E2:C0
const uint8_t JOYSTICK_MAC[6] = {0x28, 0x56, 0x2F, 0x49, 0xE2, 0xC0};

// MAC-Adresse dieses Boards laut Vorgabe: AA:AA:AA:AA:AA:AA

AccelStepper motorX(AccelStepper::DRIVER, X_STEP_PIN, X_DIR_PIN);
AccelStepper motorY(AccelStepper::DRIVER, Y_STEP_PIN, Y_DIR_PIN);

enum PacketKind : uint8_t {
  PACKET_POSITION = 1,
  PACKET_JOYSTICK = 2
};

// Binäre Pakete: Die Sender müssen dieselben Feldtypen und dieselbe Reihenfolge nutzen.
struct __attribute__((packed)) PositionPacket {
  int32_t pX;
  int32_t pY;
};

struct __attribute__((packed)) JoystickPacket {
  uint8_t Id;
  int16_t vX;
  int16_t vY;
  int16_t vZ;
};

struct __attribute__((packed)) StatusPacket {
  uint8_t kind;
  int32_t pX;
  int32_t pY;
};

// Callback und loop teilen sich diese Werte.
// Der Callback kopiert nur das Paket; Motoren werden ausschließlich in loop() bedient.
portMUX_TYPE packetMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool pendingPosition = false;
volatile bool pendingJoystick = false;
PositionPacket receivedPosition;
JoystickPacket receivedJoystick;
volatile uint32_t lastJoystickPacketMs = 0;

enum Mode : uint8_t { MODE_MANUAL, MODE_AUTOMATIC };
Mode mode = MODE_MANUAL;

float manualSpeedX = 0.0f;
float manualSpeedY = 0.0f;
uint32_t lastRampUpdateUs = 0;

bool wasMoving = false;
uint32_t lastReportMs = 0;

// Berechnet die Zielposition derselben Winkelposition,
// aber mit dem kürzesten Weg ab der aktuellen (unbeschränkten) Schrittposition.
long shortestWrappedTarget(long current, long requested) {
  long target = requested;
  long delta = target - current;

  if (delta > HALF_REV) {
    target -= ((delta + HALF_REV - 1) / STEPS_PER_REV) * STEPS_PER_REV;
  } else if (delta < -HALF_REV) {
    target += ((-delta + HALF_REV - 1) / STEPS_PER_REV) * STEPS_PER_REV;
  }

  // Exakter Halbkreis: Richtung bleibt deterministisch.
  return target;
}

// Mappt eine beliebig lange Schrittposition zurück auf [-40000, 39999].
int32_t wrappedPosition(long position) {
  long value = (position + HALF_REV) % STEPS_PER_REV;
  if (value < 0) value += STEPS_PER_REV;
  return static_cast<int32_t>(value - HALF_REV);
}

bool macEquals(const uint8_t *a, const uint8_t *b) {
  return memcmp(a, b, 6) == 0;
}

void onDataReceived(const uint8_t *mac, const uint8_t *data, int len) {
  Serial.println("Package received!");
  if (macEquals(mac, CONTROL_MAC) && len == sizeof(PositionPacket)) {
    PositionPacket packet;
    memcpy(&packet, data, sizeof(packet));

    if (packet.pX < -HALF_REV || packet.pX > HALF_REV ||
        packet.pY < -HALF_REV || packet.pY > HALF_REV) {
      return;
    }

    portENTER_CRITICAL(&packetMux);
    receivedPosition = packet;  // neuester Positionsbefehl ersetzt einen älteren
    pendingPosition = true;
    portEXIT_CRITICAL(&packetMux);
    return;
  }

  if (macEquals(mac, JOYSTICK_MAC) && len == sizeof(JoystickPacket)) {
    JoystickPacket packet;
    memcpy(&packet, data, sizeof(packet));
    
    Serial.print("vX: ");
    Serial.println(packet.vX);
    Serial.print("vY: ");
    Serial.println(packet.vY);
    
    // Nur gültige Joystickwerte akzeptieren.
    if (packet.vX < -512 || packet.vX > 512 ||
        packet.vY < -512 || packet.vY > 512) {
      return;
    }

    portENTER_CRITICAL(&packetMux);
    receivedJoystick = packet;  // bei hoher Rate zählt der aktuellste Wert
    pendingJoystick = true;
    lastJoystickPacketMs = millis();
    portEXIT_CRITICAL(&packetMux);
  }
}

float joystickToSpeed(int16_t value) {
  if (abs(value) <= JOYSTICK_DEADZONE) return 0.0f;

  // Wertebereich asymmetrisch: -512 bis +511.
  float normalized = (value < 0)
      ? (float)value / 512.0f
      : (float)value / 511.0f;

  return normalized * MAX_SPEED;
}

float approach(float current, float target, float maxChange) {
  if (current < target) return min(current + maxChange, target);
  if (current > target) return max(current - maxChange, target);
  return current;
}

void sendPositionToPeers() {
  StatusPacket packet;
  packet.kind = PACKET_POSITION;
  packet.pX = wrappedPosition(motorX.currentPosition());
  packet.pY = wrappedPosition(motorY.currentPosition());

  esp_now_send(CONTROL_MAC, reinterpret_cast<const uint8_t *>(&packet), sizeof(packet));
  esp_now_send(JOYSTICK_MAC, reinterpret_cast<const uint8_t *>(&packet), sizeof(packet));
}

void setup() {
  Serial.begin(115200);
  delay(1000);

  pinMode(ENABLE_PIN, OUTPUT);
  digitalWrite(ENABLE_PIN, LOW);  // typische CNC-V4-Belegung: LOW aktiviert

  motorX.setMaxSpeed(MAX_SPEED);
  motorX.setAcceleration(ACCELERATION);
  motorY.setMaxSpeed(MAX_SPEED);
  motorY.setAcceleration(ACCELERATION);

  // ESP-NOW initialisieren.
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);

  Serial.print("Nano ESP32 STA-MAC: ");
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK) {
    Serial.println("Fehler: ESP-NOW konnte nicht gestartet werden.");
    while (true) delay(1000);
  }

  esp_now_register_recv_cb(onDataReceived);

  // Peers für unverschlüsseltes Unicast-Senden registrieren.
  esp_now_peer_info_t peer = {};
  peer.channel = 0;      // aktueller Wi-Fi-Kanal
  peer.encrypt = false;

  memcpy(peer.peer_addr, CONTROL_MAC, 6);
  if (esp_now_add_peer(&peer) != ESP_OK) {
    Serial.println("Warnung: Steuerungs-Peer konnte nicht hinzugefügt werden.");
  }

  memcpy(peer.peer_addr, JOYSTICK_MAC, 6);
  if (esp_now_add_peer(&peer) != ESP_OK) {
    Serial.println("Warnung: Joystick-Peer konnte nicht hinzugefügt werden.");
  }

  lastRampUpdateUs = micros();
  lastReportMs = millis();
}

void loop() {
  // Paketdaten atomar aus dem Empfangs-Callback übernehmen.
  bool havePosition = false;
  bool haveJoystick = false;
  PositionPacket positionPacket;
  JoystickPacket joystickPacket;

  portENTER_CRITICAL(&packetMux);
  if (pendingPosition) {
    positionPacket = receivedPosition;
    pendingPosition = false;
    havePosition = true;
  }
  if (pendingJoystick) {
    joystickPacket = receivedJoystick;
    pendingJoystick = false;
    haveJoystick = true;
  }
  portEXIT_CRITICAL(&packetMux);

  // Automatikbefehl hat Vorrang. Während seiner Fahrt werden Joystickpakete ignoriert.
  if (havePosition) {
    long targetX = shortestWrappedTarget(motorX.currentPosition(), positionPacket.pX);
    long targetY = shortestWrappedTarget(motorY.currentPosition(), positionPacket.pY);

    motorX.moveTo(targetX);
    motorY.moveTo(targetY);

    manualSpeedX = 0.0f;
    manualSpeedY = 0.0f;
    mode = MODE_AUTOMATIC;
  }

  if (mode == MODE_AUTOMATIC) {
    motorX.run();
    motorY.run();

    if (motorX.distanceToGo() == 0 && motorY.distanceToGo() == 0) {
      mode = MODE_MANUAL;
      manualSpeedX = 0.0f;
      manualSpeedY = 0.0f;
      sendPositionToPeers();
      wasMoving = false;
    }
  } else {
    // Im manuellen Modus Joystickwerte als Sollgeschwindigkeit verwenden.
    if (haveJoystick) {
      manualSpeedX = joystickToSpeed(joystickPacket.vX);
      manualSpeedY = joystickToSpeed(joystickPacket.vY);
    }

    uint32_t nowMs;
    portENTER_CRITICAL(&packetMux);
    nowMs = lastJoystickPacketMs;
    portEXIT_CRITICAL(&packetMux);

    // Bei Funkstille kontrolliert auf null abbremsen.
    if ((uint32_t)(millis() - nowMs) > JOYSTICK_TIMEOUT_MS) {
      manualSpeedX = 0.0f;
      manualSpeedY = 0.0f;
    }

    uint32_t nowUs = micros();
    float dt = (uint32_t)(nowUs - lastRampUpdateUs) * 1.0e-6f;
    lastRampUpdateUs = nowUs;

    // Begrenze einen ungewöhnlich langen Loop-Durchlauf, damit keine
    // übergroße Geschwindigkeitssprung-Korrektur entsteht.
    dt = min(dt, 0.02f);
    const float maxChange = ACCELERATION * dt;

    static float actualSpeedX = 0.0f;
    static float actualSpeedY = 0.0f;

    actualSpeedX = approach(actualSpeedX, manualSpeedX, maxChange);
    actualSpeedY = approach(actualSpeedY, manualSpeedY, maxChange);

    motorX.setSpeed(actualSpeedX);
    motorY.setSpeed(actualSpeedY);

    motorX.runSpeed();
    motorY.runSpeed();
  }

  bool moving = (motorX.speed() != 0.0f || motorY.speed() != 0.0f ||
                 motorX.distanceToGo() != 0 || motorY.distanceToGo() != 0);

  uint32_t nowMs = millis();
  if (moving && (uint32_t)(nowMs - lastReportMs) >= REPORT_INTERVAL_MS) {
    sendPositionToPeers();
    lastReportMs = nowMs;
  }

  if (!moving && wasMoving) {
    sendPositionToPeers();
    lastReportMs = nowMs;
  }

  wasMoving = moving;
}
