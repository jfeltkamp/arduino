/*
 * Ausrichtungssteuerung.ino — Nano ESP32: eigenständige ESP-NOW-Motorsteuerung
 * esp32 core 2.0.18-arduino.5 / ESP-IDF 4.4, AccelStepper.
 */
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <AsterixConfig.h>
#include <MotionEngine.h>
AxisRuntime ax(ALIGN_X_STEP_PIN,ALIGN_X_DIR_PIN,ALIGN_X_ENABLED,ALIGN_X_MAX_SPEED,ALIGN_X_ACCEL);
AxisRuntime ay(ALIGN_Y_STEP_PIN,ALIGN_Y_DIR_PIN,ALIGN_Y_ENABLED,ALIGN_Y_MAX_SPEED,ALIGN_Y_ACCEL);
AxisRuntime az(ALIGN_Z_STEP_PIN,ALIGN_Z_DIR_PIN,ALIGN_Z_ENABLED,ALIGN_Z_MAX_SPEED,ALIGN_Z_ACCEL);
MotionEngine motion(ax,ay,az);
uint8_t MotionEngine::controllerTarget(){return DST_ALIGN;}
uint8_t MotionEngine::controllerSource(){return SRC_RASPI;}
static QueueHandle_t rxQueue; static uint32_t sequenceNo=1,lastStatus=0,lastWifiAttempt=0; static bool wasMoving=false,otaStarted=false;
void onEspNowReceive(const uint8_t *mac,const uint8_t *data,int len) {
  (void)mac; if(len!=(int)sizeof(EspNowMessage))return; EspNowMessage m;memcpy(&m,data,sizeof(m));if(rxQueue)xQueueSend(rxQueue,&m,0);
}
bool sendStatus() { EspNowMessage m=motion.status(DST_ALIGN,sequenceNo++);return esp_now_send(MAC_FOCUS,(const uint8_t*)&m,sizeof(m))==ESP_OK; }
void beginOta(){ArduinoOTA.setHostname(ALIGN_OTA_HOSTNAME);ArduinoOTA.setPassword(OTA_PASSWORD);ArduinoOTA.onStart([](){motion.stopAll();});ArduinoOTA.begin();}
void setup(){
  motion.begin(ALIGN_ENABLE_PIN); WiFi.mode(WIFI_STA);WiFi.setSleep(false);esp_wifi_set_channel(SYSTEM_WIFI_CHANNEL,WIFI_SECOND_CHAN_NONE);
  if(esp_now_init()==ESP_OK){rxQueue=xQueueCreate(ESP_NOW_QUEUE_DEPTH,sizeof(EspNowMessage));esp_now_register_recv_cb(onEspNowReceive);
    esp_now_peer_info_t peer={};memcpy(peer.peer_addr,MAC_FOCUS,6);peer.channel=0;peer.encrypt=false;esp_now_add_peer(&peer);}
  lastWifiAttempt=millis()-15000;
}
void loop(){
  uint32_t now=millis();
  if(rxQueue){EspNowMessage m;while(xQueueReceive(rxQueue,&m,0)==pdTRUE)if(m.target==DST_ALIGN&&m.type!=MSG_STATUS)motion.accept(m,now);}
  motion.tick(now);
  if(WiFi.status()!=WL_CONNECTED&&(uint32_t)(now-lastWifiAttempt)>=15000){lastWifiAttempt=now;WiFi.begin(SYSTEM_WIFI_SSID,SYSTEM_WIFI_PASSWORD);}
  if(WiFi.status()==WL_CONNECTED&&!otaStarted){beginOta();otaStarted=true;} if(otaStarted)ArduinoOTA.handle();
  bool moving=motion.moving();
  if(moving&&(uint32_t)(now-lastStatus)>=STATUS_INTERVAL_MS){lastStatus=now;sendStatus();}
  if(wasMoving&&!moving)sendStatus(); wasMoving=moving; yield();
}
