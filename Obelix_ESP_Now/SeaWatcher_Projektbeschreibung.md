# SeaWatcher Projektbeschreibung 

Das umzusetzende Projekt besteht aus drei miteinander kommunizierenden Geräten. Alle Geräte haben als zentrale 
Steuereinheit ein Eintwicklungsboard mit ESP32 und kommunizieren über ESP Now miteinander. Die Programmierung der 
Boards erfolgt über die Arduino IDE in C++.

Die Geräte sind:

1. Kamerasteuerung (Arduino Nano ESP32, MAC Adresse: AA:AA:AA:AA:AA:AA).
2. Motorsteuerung für X-Y-Achse (Arduino Nano ESP32, MAC Adresse: E4:B0:63:AD:CA:B4)..
3. Handsteuerung (ESP32 WROOM-32 DEV BOARD, MAC Adresse: 28:56:2F:49:E2:C0).

Die Verbindung der Geräte miteinander ist optional. Alle Geräte funktionieren auch, wenn eins der anderen Geräte oder 
alle anderen Geräte nicht verbunden sind. Jedes Gerät kann auch im laufenden Betrieb der anderen Geräte hinzugefügt 
werden.


## 1. Kamerasteuerung

Die Kamerasteuerung hat genau wie die Motorsteuerung einen Arduino Nano ESP32 und ist mit USB an einen RaspberryPi 
angeschlossen, um über die Serielle Schnittstelle mit dem RaspberryPi Daten auszutauschen.

Der Arduino Nano ESP32 ist auf ein CNC Shield V4 Expansion Board installiert ist. Die Hardware Motortreiber sind zwei 
TMC2208 auf den X- und Y-Positionen beim CNC Shield.

Die maximale Geschwindigkeit der Steuermotoren ist 400 Steps pro Sekunde, die Beschleunigung ist 1000 Steps/s^2 .

Die Kamera-Steuerung erhält über die serielle Schnittstelle vom Raspberry Pi Positionsdaten (px, py) oder 
Bewegungsdaten (vx, vy), die über ESP Now an die Motorsteuerung übertragen werden.

Die Bewegungsdaten werden wie beim Joystick 4 Mal pro Sekunde übertragen, ohne dass eine Antwort erwartet wird.
Die Positionsdaten werden einmalig an die Motorsteuerung übertragen und erwarten eine Bestätigung durch ein 
Datenobjekt, dass die gesendeten Daten enthält und einen Parameter „status“ mit dem Wert „OK“. 

Die Daten der aktuellen Position, die laufend von der Motorsteuerung empfangen werden, werden über die serielle 
Schnittstelle an den Raspberry Pi zurück übertragen.

## 2. Motorsteuerung

Die Motorsteuerung steuert zwei Nema-17 Schrittmotoren für die X- und Y-Achse der Kamera.  
Aufbau: 
Der Arduino Nano ESP32 ist auf ein „CNC Shield V4 Expansion Board“ montiert und steuert zwei Hardware-Treiber TMC2208 
auf der X-Achse und Y-Achse (Z-Achse ungenutzt). Bitte berücksichtige das beim Pin-Out.
An die Schrittmotoren sind 1:50-Getriebe angeschlossen und sie verwenden ein 1/8-Micro-Stepping, so dass eine volle 
Drehung der Kamera 80000 Schritte erfordert. Die Kamera kann sich beliebig im Kreis drehen, weil sie weder verkabelt 
ist, noch Anschläge hat.   
Der Arduino Nano ESP32 soll die Library AccelStepper.h verwenden. Die maximale Beschleunigung soll 1000 Schritte pro 
Sekunde betragen. Die maximale Geschwindigkeit soll 2000 Schritte proSekunde betragen. Höchste Priorität hat, dass die 
Bewegungen der Kamera fließend sind und nicht stocken. Falls der Arduino Nano ESP32 während der Bewegung der Kamera 
noch andere Aufgaben ausführt, dürfen diese die Kontinuität der Bewegung möglichst nicht stören. 

Es gibt zwei Arten, die Motoren zu bewegen:

1. Automatisch: Über direkte Positionsangaben die von der Kamerasteuerung gesendet werden. Sendet die Kamerasteuerung 
   ein Daten-Objekt mit den Werten „px“ und „py“ die im Wertebereich -40000 bis 40000 liegen, und die Werte valide 
   sind, dann wird eine Antwort an die Kamerasteuerung mit demselben Objekt und einem zusätzlichen Parameter 
   „status = OK“ zurückgesendet. Danach fährt die Kamera auf dem kürzesten Weg zu dieser Position und bleibt dort 
   stehen. Während die Kamera zu dieser Position fährt, werden alle anderen eingehenden Datenpakete (z.B. von der 
   Handsteuerung) ignoriert. 
2. Manuell: Die Handsteuerung sendet ein Objekt mit analogen Werten „vx“ und „vy“ die im Wertebereich -512 bis 511 
   liegen. Diese werden umgerechnet auf die maximale vorwärts bzw. rückwärts Geschwindigkeit. Wenn länger als 
   1 Sekunde kein Datenpaket von der Handsteuerung empfangen wurde, wird die Geschwindigkeit mit Entschleunigung 
   auf Null gesetzt.

Während die Motoren bewegt werden, sendet die Motorsteuerung einmal pro Sekunde Statusdaten an die Kamerasteuerung. 
Die Statusdaten enthalten die aktuelle Position, die aktuelle Geschwindigkeit und die Anzahl der Schritte pro 
Umdrehung (80000). Wenn die Motoren eine Ruhe-Position erreicht haben, werden ebenfalls die Statusdaten an die 
Kamerasteuerung übertragen. 

## 3. Handsteuerung

Die Handsteuerung soll sich sowohl mit der Motorsteuerung und der Kamerasteuerung verbinden. Die Verbindung zu diesen 
Geräten ist optional. Wenn die Motorsteuerung oder die Kamerasteuerung nicht erreichbar ist, hat das keinen Einfluss 
auf die Verbindung mit dem anderen Gerät. 

Aufbau der Handsteuerung: Die Handsteuerung hat ein ESP32 WROOM-32 DEV BOARD, an das 2 Joysticks mit Potentiometern 
für je zwei Richtungen angeschlossen sind. Ein Joystick ist für die Motorsteuerung zuständig, der andere für die 
Kamerasteuerung.

Außerdem ist ein Taster an einen digital-Input angeschlossen. 

Der Taster sendet ein einfaches Action-Signal an die Kamerasteuerung, das diese selbst auswertet, indem sie z.B. ein 
Foto macht oder eine Video-Aufnahme startet.

Mit dem Joystick für die Motorsteuerung werden die Motoren für X- und Y-Achsen bewegt. 
Es ist zu beachten, dass die analogen Regler möglicherweise nicht exakt mittig stehen, wenn der Joystick in der 
Ruheposition ist.

Wenn der Joystick aus der Ruheposition heraus bewegt wird, werden 4 Mal pro Sekunden die X und Y Parameter für die 
Geschwindigkeit als „vx“ und „vy“ an die Motorsteuerung gesendet. Dabei ist zu beachten, dass die Analogen Werte in 
einem gewissen Bereich schwanken. Um eine ruhige Fahrt der Schrittmotoren zu gewährleisten, soll die Geschwindigkeit 
nur geändert werden, wenn die Analogen Eingabewerte einen definierbaren Toleranzbereich für die Schwankungen übersteigt. 
Wenn die Toleranz nicht überschritten wird, werden dieselben Werte erneut gesendet. Wenn nur ein Wert den 
Toleranzbereich überschreitet, wird auch nur dieser Wert aktualisiert, während der andere wiederholt wird.

Wenn der Joystick in die Ruheposition zurückkehrt, soll eine Sekunde lang (also 4 Mal nacheinander) die Geschwindigkeit 
beider Achsen auf Null gesetzt werden (durch Senden von vx=0 und vy=0), danach werden keine Werte mehr übermittelt, 
bis der Joystick wieder aus der Ruheposition bewegt wird. 

Der Joystick für die Kamerasteuerung funktioniert genau so. Auch dieser steuert Motoren, die jedoch nicht die Richtung,
sondern mit der horizontalen Richtung die Bildschärfe und mit der vertikalen Richtung den Zoom der Kamera einstellt. 
Das Datenpaket, das die Handsteuerung an die Kamerasteuerung sendet, enthält die Parameter „vz“ für den Zoom und „vf“ 
für die Bildschärfe. Der Wertebereich beider Parameter ist -512 bis 511.

Alle Datenpakete, die von der Handsteuerung versendet werden, brauchen keine Bestätigung von der Motorsteuerung oder 
Kamerasteuerung. Wenn sie nicht ankommen, sind sie eben verloren. Kamerasteuerung und Motorsteuerung müssen über 
entsprechende Mechanismen verfügen, dass die Geschwindigkeiten auf Null gesetzt werden, wenn der Kontakt zur 
Handsteuerung verloren geht oder korrupte Daten sendet.

