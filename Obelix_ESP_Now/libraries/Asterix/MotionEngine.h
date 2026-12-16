// Gemeinsame Motion-Engine; jede Skizze enthält eine identische lokale Kopie.
#pragma once
#include <AccelStepper.h>
#include <AsterixConfig.h>

struct AxisRuntime {
  AccelStepper motor;
  bool enabled;
  float maxSpeed, acceleration;
  int32_t demand;
  AxisRuntime(uint8_t stepPin, uint8_t dirPin, bool en, float vmax, float accel)
    : motor(AccelStepper::DRIVER, stepPin, dirPin), enabled(en),
      maxSpeed(vmax), acceleration(accel), demand(0) {}
};

class MotionEngine {
 public:
  AxisRuntime *a[3];
  MotionMode mode=MODE_IDLE;
  SourceId owner=SRC_RASPI;
  uint32_t lastRunCommand=0;
  explicit MotionEngine(AxisRuntime &x, AxisRuntime &y, AxisRuntime &z) { a[0]=&x; a[1]=&y; a[2]=&z; }
  void begin(uint8_t enablePin) {
    pinMode(enablePin, OUTPUT); digitalWrite(enablePin, LOW);  // Gemeinsames ENABLE aktivieren (LOW-aktiv)
    for(int i=0;i<3;i++) if(a[i]->enabled) {
      a[i]->motor.setMaxSpeed(a[i]->maxSpeed);
      a[i]->motor.setAcceleration(a[i]->acceleration);
    }
  }
  bool moving() const {
    if(mode==MODE_RUNSPEED) { for(int i=0;i<3;i++) if(a[i]->enabled && a[i]->demand!=0) return true; return false; }
    if(mode==MODE_GOTO || mode==MODE_ADJUST) { for(int i=0;i<3;i++) if(a[i]->enabled && a[i]->motor.distanceToGo()!=0) return true; }
    return false;
  }
  bool idle() const { return mode==MODE_IDLE && !moving(); }
  // Achse sauber anhalten: Ziel = aktuelle Position, Speed und Rampe zurücksetzen.
  // Nur aufrufen, wenn die Achse stehen soll!
  void haltAxis(int i) {
    a[i]->demand = 0;
    a[i]->motor.setCurrentPosition(a[i]->motor.currentPosition());
  }
  void stopAll() { for(int i=0;i<3;i++) if(a[i]->enabled) haltAxis(i); mode=MODE_IDLE; }
  uint8_t enabledFlags() const { uint8_t f=0; for(int i=0;i<3;i++) if(a[i]->enabled) f|=(1<<i); return f; }
  // Gibt true zurück, wenn das Paket angenommen wurde. Nur im loop() aufrufen.
  bool accept(const EspNowMessage &m, uint32_t now) {
    if(m.target!=controllerTarget() || (m.source!=SRC_JOYSTICK && m.source!=SRC_RASPI)) return false;
    if(m.type==MSG_STATUS || (m.source==SRC_JOYSTICK && m.type!=MSG_RUN_SPEED)) return false;
    if(mode!=MODE_IDLE && m.source!=owner) return false; // Quellensperre aktiv
    if(mode==MODE_GOTO || mode==MODE_ADJUST) return false; // Absolut-/Relativfahrt läuft unteilbar
    if(mode==MODE_RUNSPEED && m.type!=MSG_RUN_SPEED) return false;
    switch(m.type) {
      case MSG_RUN_SPEED:
        if(mode==MODE_IDLE) owner=(SourceId)m.source;
        owner=(SourceId)m.source; lastRunCommand=now; mode=MODE_RUNSPEED;
        for(int i=0;i<3;i++) if(a[i]->enabled && (m.flags&(1<<i))) {
          int32_t v=i==0?m.x:(i==1?m.y:m.z);
          if(v < -512) v=-512; if(v>512) v=512;
          a[i]->demand=v;
          if(v==0) haltAxis(i); // Nullwert muss auch nach IDLE im Status als 0 erscheinen
        }
        if(!moving()) mode=MODE_IDLE;
        return true;
      case MSG_GOTO:
      case MSG_ADJUST:
        if(!idle()) return false;
        for(int i=0;i<3;i++) if(a[i]->enabled) haltAxis(i);
        owner=(SourceId)m.source; mode=(m.type==MSG_GOTO)?MODE_GOTO:MODE_ADJUST;
        for(int i=0;i<3;i++) if(a[i]->enabled && (m.flags&(1<<i))) {
          int32_t v=i==0?m.x:(i==1?m.y:m.z);
          if(m.type==MSG_GOTO) a[i]->motor.moveTo(v);
          else { if(v < -1000) v=-1000; if(v>1000) v=1000; a[i]->motor.move(v); }
          a[i]->demand=0;
        }
        if(!moving()) mode=MODE_IDLE;
        return true;
      case MSG_SET_POSITION:
        if(!idle()) return false;
        for(int i=0;i<3;i++) if(a[i]->enabled && (m.flags&(1<<i))) {
          int32_t v=i==0?m.x:(i==1?m.y:m.z);
          a[i]->motor.setCurrentPosition(v);
          a[i]->demand=0;
        }
        return true;
      default: return false;
    }
  }
  // Häufig im loop() aufrufen; runSpeed ist nicht blockierend.
  void tick(uint32_t now) {
    if(mode==MODE_RUNSPEED && (uint32_t)(now-lastRunCommand)>RUNSPEED_TIMEOUT_MS) {
      for(int i=0;i<3;i++) { a[i]->demand=0; a[i]->motor.setSpeed(0); }
      mode=MODE_IDLE;
    }
    for(int i=0;i<3;i++) if(a[i]->enabled) {
      if(mode==MODE_RUNSPEED) {
        float speed=((float)a[i]->demand/512.0f)*a[i]->maxSpeed;
        a[i]->motor.setSpeed(speed); if(a[i]->demand!=0) a[i]->motor.runSpeed();
      } else if(mode==MODE_GOTO || mode==MODE_ADJUST) a[i]->motor.run();
    }
    if((mode==MODE_GOTO || mode==MODE_ADJUST) && !moving()) mode=MODE_IDLE;
  }
  EspNowMessage status(uint8_t target, uint32_t seq) const {
    EspNowMessage m={}; m.type=MSG_STATUS; m.source=controllerSource(); m.target=target;
    m.flags=enabledFlags(); m.sequence=seq; m.mode=mode; m.moving=moving()?1:0;
    for(int i=0;i<3;i++) if(a[i]->enabled) {
      int32_t p=a[i]->motor.currentPosition(); int32_t s=(int32_t)(a[i]->motor.speed()+((a[i]->motor.speed()>=0)?0.5f:-0.5f));
      if(i==0){m.posX=p;m.speedX=s;} else if(i==1){m.posY=p;m.speedY=s;} else {m.posZ=p;m.speedZ=s;}
    }
    return m;
  }
  static uint8_t controllerTarget();
  static uint8_t controllerSource();
};
