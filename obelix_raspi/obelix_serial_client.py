#!/usr/bin/env python3
# Beispielclient für Raspberry Pi 5 — Kommentare und Bedienung auf Deutsch.
# Abhängigkeit: python3 -m pip install pyserial
import json
import threading
import time
import sys
import serial
from serial import SerialException
from obelix_config import ObelixConfig

class ObelixSerialClient:
    def __init__(self, commander,  port, baudrate):
        self.commander = commander
        self.port = port
        self.baudrate = baudrate
        self._ser = None
        self._stop = threading.Event()
        self._reader = None
        self._write_lock = threading.Lock()

    def open(self) -> bool:
        """Port öffnen; bei fehlendem USB-Gerät ohne Absturz zurückkehren."""
        try:
            self._ser = serial.Serial(self.port, self.baudrate, timeout=0.5, write_timeout=1)
            self._stop.clear()
            self._reader = threading.Thread(target=self._read_loop, name="serial-status", daemon=True)
            self._reader.start()
            print(f"Verbunden: {self.port} @ {self.baudrate}")
            return True
        except (SerialException, OSError) as exc:
            print(f"Serieller Anschluss nicht verfügbar ({self.port}): {exc}", file=sys.stderr)
            self._ser = None
            return False

    def send(self, command: dict) -> bool:
        """JSON-Kommando zeilenweise senden; keine Ausnahme bei Disconnect."""
        if not self._ser or not self._ser.is_open:
            print("Nicht verbunden; Kommando nicht gesendet.", file=sys.stderr)
            return False
        try:
            payload = json.dumps(command, separators=(",", ":"), ensure_ascii=False) + "\n"
            with self._write_lock:
                self._ser.write(payload.encode("utf-8"))
                self._ser.flush()
            return True
        except (SerialException, OSError) as exc:
            print(f"Senden fehlgeschlagen (Verbindung getrennt?): {exc}", file=sys.stderr)
            return False

    def _read_loop(self) -> None:
        while not self._stop.is_set():
            try:
                if not self._ser or not self._ser.is_open:
                    break
                raw = self._ser.readline()
                if not raw:
                    continue
                text = raw.decode("utf-8", errors="replace").strip()
                try:
                    obj = json.loads(text)
                    self.commander.update_settings(json.dumps(obj, ensure_ascii=False))
                except json.JSONDecodeError:
                    print(f"Nicht-JSON von Steuerung: {text}")
            except (SerialException, OSError) as exc:
                if not self._stop.is_set():
                    print(f"Lesefehler/USB getrennt: {exc}", file=sys.stderr)
                break

    def close(self) -> None:
        self._stop.set()
        if self._reader and self._reader.is_alive():
            self._reader.join(timeout=1.0)
        if self._ser:
            try:
                self._ser.close()
            except (SerialException, OSError):
                pass
        self._ser = None


def main() -> int:
    # Port ggf. anpassen: /dev/ttyACM0 oder /dev/ttyUSB0.
    port = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM1"
    client = ObelixSerialClient(port, 115200)
    if not client.open():
        return 1
    try:
        # Beispiel: langsame Fahrt der Fokus-X-Achse; Nullwert stoppt explizit.
        client.send({"cmd": "runspeed", "to": "focus", "x": 164})
        time.sleep(0.5)
        client.send({"cmd": "runspeed", "to": "focus", "x": 0})
        # Weitere Beispiele (auskommentiert):
        # client.send({"cmd": "goto", "to": "focus", "x": 1200})
        client.send({"cmd": "adjust", "to": "align", "axis": "y", "steps": 500})
        # client.send({"cmd": "setpos", "to": "focus", "x": 0})
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        print("Beenden …")
    finally:
        # Sicherheitsbest effort: explizit Null-RunSpeed bei normalem Abbruch.
        client.send({"cmd": "runspeed", "to": "focus", "x": 0, "y": 0, "z": 0})
        client.close()
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
