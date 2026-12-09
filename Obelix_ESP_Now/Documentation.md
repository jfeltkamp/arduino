# Schnittstellen & Inbetriebnahme

## Aufbau

- Zwei Arduino Nano ESP32, jeweils Keyestudio CNC Shield V4 und bis zu drei TMC2208 (X/Y/Z).
- Raspberry Pi 5 ↔ USB-Serial-JSON ↔ **Fokussteuerung** ↔ ESP-NOW ↔ **Ausrichtungssteuerung**.
- Joystick (separater ESP32-Sketch ist nicht enthalten) sendet das unten beschriebene gepackte ESP-NOW-Format. Die Fokussteuerung leitet Joystick-Pakete mit Ziel `ALIGN` an die Ausrichtungssteuerung weiter.
- Die gemeinsame Enable-Leitung ist **active LOW**. Die Engine setzt D8 auf LOW, um die Treiber zu aktivieren. Stellen Sie sicher, dass Shield, Nano-Variante und Treiberverdrahtung genau dazu passen. CNC-Shield V4/ESP32-Pinbelegung kann je Revision variieren.

## Dateien / Einbau

`Fokussteuerung/Fokussteuerung.ino` und `Ausrichtungssteuerung/Ausrichtungssteuerung.ino` jeweils in einem gleichnamigen Arduino-Sketchordner öffnen. `MotionEngine.h` und `SystemConfig.h` liegen als lokale Includes bei. Zusätzlich `libraries/SystemConfig/SystemConfig.h` in den Sketchbook-Library-Ordner kopieren (`<Sketchbook>/libraries/SystemConfig/SystemConfig.h`).

Benötigt: Boardpaket **esp32 by Espressif Systems 2.0.18-arduino.5**, Board `Arduino Nano ESP32` / FQBN `arduino:esp32:nano_nora`; Bibliotheken **AccelStepper** und **ArduinoJson 7**. WiFi, esp_now und ArduinoOTA gehören zum ESP32-Core. ESP-NOW RX ist bewusst für die ESP-IDF-4.4-Core-API implementiert: `esp_now_register_recv_cb(const uint8_t *mac, const uint8_t *data, int len)`.

## Konfiguration

In `SystemConfig.h` SSID/Passwort, OTA-Passwort, OTA-Namen, echte MAC-Adressen, pro Controller aktivierte Achsen, Grenzwerte und Pins anpassen. Für den Nano ESP32 die **D-Pin-Bezeichnungen** verwenden (z. B. `D2`), nicht GPIO-Nummern verwechseln. Standard-Zuordnung: X STEP D2 / DIR D5, Y STEP D3 / DIR D6, Z STEP D4 / DIR D7, gemeinsames ENABLE D8 (LOW = aktiv). Motorstrom und Mikroschritte am TMC2208 passend zur Mechanik einstellen.

MAC lokal ausgeben, z. B. `Serial.println(WiFi.macAddress());` im Diagnose-Sketch (STA-MAC verwenden); Dummy-MACs ersetzen. ESP-NOW und WLAN teilen sich den Kanal: bei erfolgreichem WLAN-Join gilt der AP-Kanal. Die Fokussteuerung fragt den Funkkanal aus; ESP-NOW-Peers mit Kanal 0 (= aktueller Kanal) folgen der aktiven Funkverbindung. AP möglichst auf festem 2,4-GHz-Kanal betreiben; falls kein AP erreichbar ist, ist `SYSTEM_WIFI_CHANNEL` der Startkanal. Joystick exakt auf denselben Kanal setzen. OTA benötigt WLAN; ESP-NOW/Motorsteuerung bleiben ohne WLAN aktiv. WLAN-Verbindung wird alle 15 s ohne blockierende Wartezeit erneut versucht. Bei erfolgreicher Verbindung wird OTA gestartet.

## USB-Serial JSON (Pi → Fokussteuerung)

Baudrate **115200**, UTF-8/ASCII, genau ein JSON-Objekt pro Zeile, Abschluss `\n` (CRLF ebenfalls akzeptiert). Zeilenpuffer ist begrenzt; überlange Zeilen werden verworfen. Eingabe ist nicht blockierend. Antwort kann ausbleiben, wenn Pi nicht liest: Ausgaben werden über einen kleinen TX-Zwischenpuffer und nur in den aktuell freien Serial-Pufferplatz gestückelt; wenn ein Datensatz noch aussteht, können neuere Ausgaben verworfen werden. Die Firmware wartet nicht auf den Pi. Ein Statusabruf antwortet mit aktueller kombinierter Momentaufnahme.

| Kommando | Felder | zulässige Werte / Effekt |
|---|---|---|
| `runspeed` | `to`, optional `x`,`y`,`z` | `to`: `focus` oder `align`; `src` optional, falls angegeben muss `raspi` sein; Achsenwerte −512…512. Wert skaliert linear `value/512 * maxSpeed` in Steps/s. Nur explizit angegebene Achsen werden aktualisiert. `0` stoppt jeweilige Achse. Quelle `raspi`. |
| `goto` | `to`, mindestens ein `x`,`y`,`z` | absolute Zielposition in Steps, −1,000,000…1,000,000. |
| `adjust` | `to`,`axis`,`steps` | `axis`: `x`,`y` oder `z`; `steps`: −1000…1000 relativ zur aktuellen Position. |
| `setpos` | `to`, mindestens eine `x`,`y`,`z` | Position auf gewünschte Steps setzen (Kalibrierung/Nullung); nur im Leerlauf. Kein physischer Verfahrweg. |
| `status` | keine | sofortige kombinierte Statusausgabe. `to` wird ignoriert. |

Beispiele:

```json
{"cmd":"runspeed","to":"focus","x":-512,"y":0}
{"cmd":"runspeed","to":"align","x":256,"z":-100}
{"cmd":"goto","to":"focus","x":12000,"z":-200}
{"cmd":"adjust","to":"align","axis":"y","steps":125}
{"cmd":"setpos","to":"focus","x":0,"y":0,"z":0}
{"cmd":"status"}
```

Ungültiges JSON, ungültige Bereichswerte oder abgelehnte lokale Befehle erzeugen `{"type":"error","error":"..."}` sofern UART-Pufferplatz vorhanden. Befehle an `align` werden über ESP-NOW versandt; asynchrones Zustell-/Motion-Accept-Acknowledgement ist nicht implementiert.

## Status JSON (Fokussteuerung → Pi)

Die Fokussteuerung sendet kompakte JSON-Zeilen: bei Anforderung, alle 1000 ms während Fokus oder Ausrichtung bewegt wird und einmal beim Übergang von Bewegung zu Stillstand. Ausrichtungsstatus löst bei aktiver Bewegung außerdem eine kombinierte Ausgabe aus. Wenn die Ausrichtung schweigt, bleibt der letzte Cache erhalten und `age_ms` wächst.

```json
{"type":"status","focus":{"x":{"pos":120,"speed":80},"y":{"pos":0,"speed":0},"moving":true,"mode":1},"align":{"x":{"pos":22,"speed":0},"moving":false,"mode":0,"age_ms":325}}
```

Nur aktivierte Achsen erscheinen. `pos` ist Step-Position, `speed` angeforderte/aktuelle AccelStepper-Geschwindigkeit (Steps/s, gerundet); `moving` boolean. `mode`: 0=IDLE, 1=RUNSPEED, 2=GOTO, 3=ADJUST. Solange kein Alignment-Paket empfangen wurde, hat `align.age_ms` den Wert −1.

## Binäres ESP-NOW-Protokoll

Beide Nano-Sketches verwenden exakt 46 Bytes, `__attribute__((packed))`, little-endian (ESP32). Joystick muss die gleiche Byte-Reihenfolge/Struktur senden. Feldreihenfolge:

| Offset | Typ | Feld | Bedeutung |
|---:|---|---|---|
| 0 | `uint8_t` | `type` | 1 RUN_SPEED, 2 GOTO, 3 ADJUST, 4 SET_POSITION, 5 STATUS |
| 1 | `uint8_t` | `source` | 1 JOYSTICK, 2 RASPI |
| 2 | `uint8_t` | `target` | 1 FOCUS, 2 ALIGN |
| 3 | `uint8_t` | `flags` | Bit0 X, Bit1 Y, Bit2 Z; übrige Bits 0 |
| 4 | `uint32_t` | `sequence` | Senderzähler; keine Quittungslogik |
| 8,12,16 | `int32_t` | `x,y,z` | RUN_SPEED: −512…512; sonst Positions-/Stepswerte |
| 20,24,28 | `int32_t` | `posX,posY,posZ` | STATUS: Position in Steps |
| 32,36,40 | `int32_t` | `speedX,speedY,speedZ` | STATUS: Steps/s |
| 44 | `uint8_t` | `mode` | STATUS MotionMode 0…3 |
| 45 | `uint8_t` | `moving` | STATUS 0/1 |

Nur Achsen mit gesetztem Flag und aktivierter Konfiguration werden beachtet. Für ADJUST nur ein Achsenbit setzen; Wert −1000…1000. GOTO/SETPOS tragen absolute Positionen in `x/y/z`. RUN_SPEED-Werte −512…512. STATUS wird von Ausrichtung an Fokus gesendet (`source=RASPI`, `target=ALIGN`); die Statusquelle ist also RASPI (Steuerungsstatus, nicht die ursprüngliche Bewegungsquelle). Beide Seiten müssen die Byte-Struktur ohne Packing-Abweichung nutzen.

Joystick-Beispielkonzept: auf jedem periodischen RunSpeed-Paket `type=1`, `source=1`, `target=1` für Fokus bzw. `2` für Alignment setzen, flags für alle kontinuierlich bedienten Achsen setzen und für losgelassene Achsen ausdrücklich Wert 0 senden; `sequence` inkrementieren. Die Joystick-MAC muss als Peer/zulässige Quelle auf Geräten bekannt sein. In dieser Version wird die MAC im Callback nicht authentifiziert; nur Format/Länge/Ziel/Quelle werden geprüft. Für nicht vertrauenswürdige Funkumgebung MAC prüfen und ESP-NOW verschlüsseln.

## Motion- und Sperrregeln / Sicherheit

- `RUNSPEED` skaliert je Achse linear über maxSpeed; letzte RunSpeed-Anweisung läuft spätestens nach **3000 ms** ohne Update aus (Demand wird 0, danach IDLE). Joystick muss daher mindestens alle 3 s senden, sinnvollerweise deutlich häufiger, inklusive Nullpaket beim Loslassen.
- Bei nicht-leerem Bewegungsmodus sperrt die zuerst akzeptierte Quelle (JOYSTICK oder RASPI) die andere. Während RUNSPEED werden nur RUN_SPEED derselben Quelle akzeptiert. GOTO/ADJUST laufen atomar; währenddessen werden alle Bewegungsbefehle ignoriert. SET_POSITION nur im IDLE. Nach Ablauf/Abschluss der Bewegung wird der Modus IDLE und die Sperre gelöst.
- Deaktivierte Achsen werden übersprungen. GOTO/ADJUST arbeiten ohne Endschalter, Homing oder Kollisionsschutz. SET_POSITION ändert nur den Zähler. Mechanische Endlagen, Strombegrenzung, Not-Aus und sichere Geschwindigkeit müssen extern berücksichtigt werden.
- ESP-NOW Callback legt nur eine Kopie in eine FreeRTOS-Queue; Motorsteuerung läuft im `loop()`. Beide Motion-Loops sind nicht blockierend. OTA-Start stoppt angeforderte Bewegung. OTA/WLAN sind nicht sicherheitsgerichtet.
