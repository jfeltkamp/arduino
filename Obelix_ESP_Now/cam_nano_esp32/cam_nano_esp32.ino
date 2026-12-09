/*
 * Fokussteuerung.ino — Nano ESP32: Raspberry-Pi-USB-JSON-Gateway + Motorsteuerung
 * Getestete Zielbasis: esp32 core 2.0.18-arduino.5 (ESP-IDF 4.4)
 * Bibliotheken: AccelStepper, ArduinoJson 7; ESP32-Core: WiFi, ArduinoOTA, esp_now.
 * ESP-NOW RX verwendet absichtlich die IDF-4.4-Signatur.
 */
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <ArduinoJson.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <AsterixConfig.h>
#include <MotionEngine.h>

AxisRuntime ax(FOCUS_X_STEP_PIN,FOCUS_X_DIR_PIN,FOCUS_X_ENABLED,FOCUS_X_MAX_SPEED,FOCUS_X_ACCEL);
AxisRuntime ay(FOCUS_Y_STEP_PIN,FOCUS_Y_DIR_PIN,FOCUS_Y_MAX_SPEED,FOCUS_Y_ACCEL);
AxisRuntime az(FOCUS_Z_STEP_PIN,FOCUS_Z_DIR_PIN,FOCUS_Z_MAX_SPEED,FOCUS_Z_ACCEL);
MotionEngine motion(ax,ay,az);
uint8_t MotionEngine::controllerTarget(){return DST_FOCUS;}
uint8_t MotionEngine::controllerSource(){return SRC_RASPI;}
static QueueHandle_t rxQueue;
static uint32_t sequenceNo=1, lastWifiAttempt=0, lastStatus=0, alignReceivedAt=0;
static bool wasMoving=false, alignValid=false;
static EspNowMessage alignStatus={};
static char lineBuffer[SERIAL_LINE_MAX]; static size_t lineLength=0; static bool discardLine=false;
static char txPending[640]; static size_t txLength=0,txOffset=0;
void queueSerialLine(const char *text,size_t length) {
  // Ein ausstehender Datensatz wird nicht überschrieben; neue Meldungen können verworfen werden.
  if(length+1>sizeof(txPending)) return;
  if(txOffset<txLength) {
    // Kompakte Latest-Value-Politik: Status ersetzt bei vollem TX-Puffer älteren Status.
    if(txOffset==0 && length>=15 && memcmp(text,"{\"type\":\"status\"",15)==0) { txLength=0; }
    else return;
  }
  memcpy(txPending,text,length); txPending[length]='\n'; txLength=length+1; txOffset=0;
}
void serviceSerialOutput() {
  if(txOffset>=txLength) return;
  int room=Serial.availableForWrite(); if(room<=0)return;
  size_t count=txLength-txOffset; if(count>(size_t)room)count=(size_t)room;
  size_t sent=Serial.write((const uint8_t*)txPending+txOffset,count); txOffset+=sent;
  if(txOffset>=txLength) txOffset=txLength=0;
}

// Callback nur validieren/kopieren; Motor-/JSON-/Serial-Arbeit bleibt im loop().
void onEspNowReceive(const uint8_t *mac,const uint8_t *data,int len) {
  (void)mac; if(len!=(int)sizeof(EspNowMessage)) return;
  EspNowMessage m; memcpy(&m,data,sizeof(m));
  if(rxQueue) xQueueSend(rxQueue,&m,0);
}

bool sendEsp(const uint8_t *mac,const EspNowMessage &m) {
  return esp_now_send(mac,(const uint8_t*)&m,sizeof(m))==ESP_OK;
}
void ensurePeer(const uint8_t *mac) {
  if(esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t peer={}; memcpy(peer.peer_addr,mac,6); peer.channel=0; // aktueller Funkkanal
  peer.encrypt=false; esp_now_add_peer(&peer);
}
void beginRadio() {
  WiFi.mode(WIFI_STA); WiFi.setSleep(false);
  esp_wifi_set_channel(SYSTEM_WIFI_CHANNEL,WIFI_SECOND_CHAN_NONE);
  if(esp_now_init()==ESP_OK) {
    rxQueue=xQueueCreate(ESP_NOW_QUEUE_DEPTH,sizeof(EspNowMessage));
    esp_now_register_recv_cb(onEspNowReceive); ensurePeer(MAC_ALIGN); ensurePeer(MAC_JOYSTICK);
  }
  lastWifiAttempt=millis()-15000;
}
void serviceWifi(uint32_t now) {
  if(WiFi.status()!=WL_CONNECTED && (uint32_t)(now-lastWifiAttempt)>=15000) {
    lastWifiAttempt=now; WiFi.begin(SYSTEM_WIFI_SSID,SYSTEM_WIFI_PASSWORD); // asynchron, kein Warten
  }
  // Bei erfolgreichem STA-Beitritt den AP-Kanal nutzen; AP muss dafür fest konfiguriert sein.
  if(WiFi.status()==WL_CONNECTED) {
    uint8_t primary=0; wifi_second_chan_t second;
    if(esp_wifi_get_channel(&primary,&second)==ESP_OK && primary!=0) {
      // ESP-NOW peers mit channel=0 folgen dem aktuellen Radio-Kanal.
    }
  }
}
void beginOta() {
  ArduinoOTA.setHostname(FOCUS_OTA_HOSTNAME); ArduinoOTA.setPassword(OTA_PASSWORD);
  ArduinoOTA.onStart([](){ motion.stopAll(); });
  ArduinoOTA.begin(); // wenn Wi-Fi nicht da ist, OTA startet nach erneutem begin() in serviceOta()
}
static bool otaStarted=false;
void serviceOta() {
  if(WiFi.status()==WL_CONNECTED && !otaStarted) { beginOta(); otaStarted=true; }
  if(otaStarted) ArduinoOTA.handle();
}

bool getInt(JsonVariantConst v,int32_t &out,int32_t lo,int32_t hi) {
  if(v.isNull() || !(v.is<int64_t>() || v.is<int32_t>())) return false;
  int64_t n=v.as<int64_t>(); if(n<lo || n>hi) return false; out=(int32_t)n; return true;
}
void replyError(const char *why) {
  StaticJsonDocument<128> doc; doc["type"]="error"; doc["error"]=why;
  char out[160]; size_t n=serializeJson(doc,out,sizeof(out));
  if(n>0) queueSerialLine(out,n);
}
void printAxis(JsonObject obj,const char *name,const EspNowMessage &m,int i) {
  JsonObject a=obj[name].to<JsonObject>();
  if(i==0){a["pos"]=m.posX;a["speed"]=m.speedX;} else if(i==1){a["pos"]=m.posY;a["speed"]=m.speedY;} else {a["pos"]=m.posZ;a["speed"]=m.speedZ;}
}
void writeStatus() {
  EspNowMessage f=motion.status(DST_FOCUS,sequenceNo++);
  StaticJsonDocument<640> doc; doc["type"]="status";
  JsonObject fo=doc["focus"].to<JsonObject>();
  if(FOCUS_X_ENABLED) printAxis(fo,"x",f,0); if(FOCUS_Y_ENABLED) printAxis(fo,"y",f,1); if(FOCUS_Z_ENABLED) printAxis(fo,"z",f,2);
  fo["moving"]=f.moving; fo["mode"]=f.mode;
  JsonObject al=doc["align"].to<JsonObject>();
  if(alignValid) {
    if(alignStatus.flags&AXIS_X) printAxis(al,"x",alignStatus,0);
    if(alignStatus.flags&AXIS_Y) printAxis(al,"y",alignStatus,1);
    if(alignStatus.flags&AXIS_Z) printAxis(al,"z",alignStatus,2);
    al["moving"]=alignStatus.moving; al["mode"]=alignStatus.mode;
    al["age_ms"]=(uint32_t)(millis()-alignReceivedAt);
  } else { al["moving"]=false; al["mode"]=MODE_IDLE; al["age_ms"]=-1; }
  char out[640]; size_t n=serializeJson(doc,out,sizeof(out));
  if(n>0) queueSerialLine(out,n);
}
void processRx() {
  if(!rxQueue)return; EspNowMessage m;
  while(xQueueReceive(rxQueue,&m,0)==pdTRUE) {
    if(m.type==MSG_STATUS && m.source==SRC_RASPI && m.target==DST_ALIGN) {
      alignStatus=m; alignReceivedAt=millis(); alignValid=true;
      if(m.moving) writeStatus(); // Align-Bewegung löst kombinierte Statusausgabe aus
    } else if(m.target==DST_FOCUS && m.type!=MSG_STATUS) motion.accept(m,millis());
  }
}
bool parseAxisFields(JsonObjectConst root,EspNowMessage &m,const char *axis=nullptr) {
  int32_t n; bool any=false;
  if(axis) {
    const char *a=axis;
    if(!strcmp(a,"x")){ if(!getInt(root["steps"],n,-1000,1000)) return false; m.flags=AXIS_X;m.x=n;return true; }
    if(!strcmp(a,"y")){ if(!getInt(root["steps"],n,-1000,1000)) return false; m.flags=AXIS_Y;m.y=n;return true; }
    if(!strcmp(a,"z")){ if(!getInt(root["steps"],n,-1000,1000)) return false; m.flags=AXIS_Z;m.z=n;return true; }
    return false;
  }
  const char *keys[3]={"x","y","z"}; int32_t *values[3]={&m.x,&m.y,&m.z};
  for(int i=0;i<3;i++) if(!root[keys[i]].isNull()) {
    int32_t lo=m.type==MSG_RUN_SPEED?-512:-1000000, hi=m.type==MSG_RUN_SPEED?512:1000000;
    if(!getInt(root[keys[i]],n,lo,hi)) return false;
    m.flags|=(1<<i); *values[i]=n; any=true;
  }
  return any;
}
void handleJson(char *line) {
  StaticJsonDocument<512> doc; DeserializationError err=deserializeJson(doc,line);
  if(err){replyError("ungueltiges JSON");return;}
  JsonObjectConst root=doc.as<JsonObjectConst>(); const char *cmd=root["cmd"]|"";
  if(!strcmp(cmd,"status")){writeStatus();return;}
  const char *src=root["src"]|"raspi";
  if(strcmp(src,"raspi")!=0){replyError("src muss raspi sein");return;}
  const char *to=root["to"]|"focus"; uint8_t target;
  if(!strcmp(to,"focus")) target=DST_FOCUS; else if(!strcmp(to,"align")) target=DST_ALIGN; else {replyError("to muss focus oder align sein");return;}
  EspNowMessage m={}; m.source=SRC_RASPI;m.target=target;m.sequence=sequenceNo++;
  if(!strcmp(cmd,"runspeed")) m.type=MSG_RUN_SPEED;
  else if(!strcmp(cmd,"goto")) m.type=MSG_GOTO;
  else if(!strcmp(cmd,"adjust")) m.type=MSG_ADJUST;
  else if(!strcmp(cmd,"setpos")) m.type=MSG_SET_POSITION;
  else {replyError("unbekannter cmd");return;}
  bool valid;
  if(m.type==MSG_ADJUST) { const char *axis=root["axis"]|""; valid=parseAxisFields(root,m,axis); }
  else valid=parseAxisFields(root,m);
  if(!valid){replyError("Achsenwert fehlt oder ausserhalb des erlaubten Bereichs");return;}
  if(target==DST_FOCUS) { if(!motion.accept(m,millis())) replyError("Befehl wegen Motion-Lock/Status abgelehnt"); }
  else { ensurePeer(MAC_ALIGN); if(!sendEsp(MAC_ALIGN,m)) replyError("ESP-NOW Senden fehlgeschlagen"); }
}
void serviceSerial() {
  // Zeichenweise ohne readString()/Timeout: Pi kann fehlen oder mitten in einer Zeile abbrechen.
  while(Serial.available()>0) {
    char c=(char)Serial.read(); if(c=='\r') continue;
    if(c=='\n') { if(!discardLine && lineLength){lineBuffer[lineLength]=0;handleJson(lineBuffer);} lineLength=0;discardLine=false; continue; }
    if(discardLine) continue;
    if(lineLength>=sizeof(lineBuffer)-1){lineLength=0;discardLine=true;continue;}
    lineBuffer[lineLength++]=c;
  }
}
void setup() {
  Serial.setTxBufferSize(1024); // verhindert, dass ein größeres Statusobjekt nie in den UART-Puffer passt
  Serial.begin(115200); motion.begin(FOCUS_ENABLE_PIN); beginRadio();
  // OTA bewusst erst nach WLAN-Connect initialisieren; Motorsteuerung/ESP-NOW arbeiten ohne AP.
}
void loop() {
  uint32_t now=millis(); serviceSerial(); serviceSerialOutput(); processRx(); motion.tick(now);
  serviceWifi(now); serviceOta();
  bool moving=motion.moving() || (alignValid && alignStatus.moving);
  if(moving && (uint32_t)(now-lastStatus)>=STATUS_INTERVAL_MS){lastStatus=now;writeStatus();}
  if(wasMoving && !moving) writeStatus();
  wasMoving=moving;
  yield();
}
