#!/usr/bin/env python3
# Beispielclient für Raspberry Pi 5 — Kommentare und Bedienung auf Deutsch.
# Abhängigkeit: python3 -m pip install pyserial
import json
import threading
import time
import sys
import serial
from serial import SerialException
from obelix_serial_converter import ObelixSerialConverter

class ObelixSerialClient:
    def __init__(self, obelix,  port, baudrate):
        self.obelix = obelix
        self.port = port
        self.baudrate = baudrate
        self._converter = ObelixSerialConverter(obelix)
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
            self.obelix.debug_msg("info", f"Verbunden: {self.port} @ {self.baudrate}")
            return True
        except (SerialException, OSError) as exc:
            self.obelix.debug_msg("error", f"Serieller Anschluss nicht verfügbar ({self.port}): {exc}")
            self._ser = None
            return False

    def send(self, cmd: str, params: dict, options: dict) -> bool:
        """JSON-Kommando zeilenweise senden; keine Ausnahme bei Disconnect."""
        if not self._ser or not self._ser.is_open:
            self.obelix.debug_msg("error", "Nicht verbunden; Kommando nicht gesendet.")
            return False
        try:
            command = self._converter.convert_command(cmd, params)
            payload = json.dumps(command, separators=(",", ":"), ensure_ascii=False) + "\n"
            with self._write_lock:
                self._ser.write(payload.encode("utf-8"))
                self._ser.flush()
            return True
        except (SerialException, OSError) as exc:
            self.obelix.debug_msg("error", f"Senden fehlgeschlagen (Verbindung getrennt?): {exc}")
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
                    response = json.loads(text)
                    self.obelix.arduino_response(self._converter.response(response))
                except json.JSONDecodeError:
                    self.obelix.debug_msg("error", f"Nicht-JSON von Steuerung: {text}")
            except (SerialException, OSError) as exc:
                if not self._stop.is_set():
                    self.obelix.debug_msg("error", f"Lesefehler/USB getrennt: {exc}")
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

