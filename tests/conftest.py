"""
Infraestructura de pytest para la P2 de STF.

Los tests arrancan el firmware en el emulador QEMU de Espressif, leen el log
del puerto serie y envían órdenes de inyección de fallos ("!inject ...") por
el mismo puerto, igual que harían con la placa real a través del cable USB.

Requisitos:
  - Firmware compilado para el emulador:   pio run -e qemu
  - QEMU de Espressif (qemu-system-xtensa). Se busca en la variable de
    entorno QEMU_XTENSA o en el PATH.
  - pip install -r tests/requirements.txt

Ejecución:
  pytest -v tests
"""

import json
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

RAIZ = Path(__file__).resolve().parent.parent
BUILD = RAIZ / ".pio" / "build" / "qemu"
SALIDA = Path(__file__).resolve().parent / "_qemu"

# Marca de tiempo del log de ESP-IDF: "I (12345) TAG: mensaje"
RE_TIEMPO = re.compile(r"^[IWE] \((\d+)\)")


# ---------------------------------------------------------------------------
# Imagen de flash
# ---------------------------------------------------------------------------

def _qemu_binario():
    candidato = os.environ.get("QEMU_XTENSA") or shutil.which("qemu-system-xtensa")
    if not candidato or not Path(candidato).exists():
        pytest.exit("No se encuentra qemu-system-xtensa. Define QEMU_XTENSA o añádelo al PATH.", 2)
    return candidato


def _combinar_imagen(destino: Path):
    """Une bootloader, tabla de particiones y aplicación en una flash de 4 MB."""
    piezas = ["0x1000", str(BUILD / "bootloader.bin"),
              "0x8000", str(BUILD / "partitions.bin"),
              "0x10000", str(BUILD / "firmware.bin")]
    for p in piezas[1::2]:
        if not Path(p).exists():
            pytest.exit(f"Falta {p}. Compila antes con: pio run -e qemu", 2)

    # esptool 5 (merge-bin --pad-to-size) o esptool 4 (merge_bin --fill-flash-size)
    v5 = [sys.executable, "-m", "esptool", "--chip", "esp32", "merge-bin",
          "-o", str(destino), "--pad-to-size", "4MB", *piezas]
    v4 = [sys.executable, "-m", "esptool", "--chip", "esp32", "merge_bin",
          "-o", str(destino), "--fill-flash-size", "4MB", *piezas]
    for orden in (v5, v4):
        if subprocess.run(orden, capture_output=True).returncode == 0:
            return
    pytest.exit("esptool no ha podido generar la imagen de flash", 2)


@pytest.fixture(scope="session")
def imagen_flash():
    SALIDA.mkdir(exist_ok=True)
    imagen = SALIDA / "flash_base.bin"
    _combinar_imagen(imagen)
    return imagen


# ---------------------------------------------------------------------------
# DUT: el ESP32 emulado
# ---------------------------------------------------------------------------

class Dut:
    """Placa emulada: lee el puerto serie y permite esperar líneas y enviar órdenes."""

    def __init__(self, qemu, flash: Path, log: Path):
        self.log_path = log
        self._buf = ""
        self._pos = 0
        self._lock = threading.Lock()
        self._vivo = True

        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            puerto = s.getsockname()[1]

        self.proc = subprocess.Popen(
            [qemu, "-machine", "esp32", "-display", "none", "-monitor", "none",
             "-drive", f"file={flash},if=mtd,format=raw",
             "-serial", f"tcp:127.0.0.1:{puerto},server=on,wait=on"],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
        )

        limite = time.time() + 20
        while True:
            try:
                self.sock = socket.create_connection(("127.0.0.1", puerto), timeout=1)
                break
            except OSError:
                if time.time() > limite or self.proc.poll() is not None:
                    raise RuntimeError("QEMU no ha abierto el puerto serie")
                time.sleep(0.2)
        self.sock.settimeout(0.2)
        self._hilo = threading.Thread(target=self._leer, daemon=True)
        self._hilo.start()

    def _leer(self):
        with open(self.log_path, "w", encoding="utf-8", newline="\n") as f:
            while self._vivo:
                try:
                    datos = self.sock.recv(4096)
                except socket.timeout:
                    continue
                except OSError:
                    break
                if not datos:
                    break
                texto = datos.decode("utf-8", errors="replace").replace("\r", "")
                f.write(texto)
                f.flush()
                with self._lock:
                    self._buf += texto

    def expect(self, patron, timeout=30):
        """Espera a que aparezca `patron` (regex) a partir de la última coincidencia."""
        regex = re.compile(patron)
        limite = time.time() + timeout
        while time.time() < limite:
            with self._lock:
                m = regex.search(self._buf, self._pos)
                if m:
                    self._pos = m.end()
                    return m
            time.sleep(0.05)
        with self._lock:
            cola = self._buf[self._pos:][-2000:]
        raise AssertionError(f"No aparece {patron!r} en {timeout} s. Últimas líneas:\n{cola}")

    def write(self, linea):
        self.sock.sendall((linea + "\n").encode())

    def esperar(self, segundos):
        """Deja correr el sistema y devuelve lo escrito desde la última coincidencia."""
        with self._lock:
            inicio = self._pos
        time.sleep(segundos)
        with self._lock:
            self._pos = len(self._buf)
            return self._buf[inicio:]

    @staticmethod
    def tiempo_ms(match):
        """Marca de tiempo del firmware (ms) de la línea donde está `match`."""
        texto = match.string
        inicio = texto.rfind("\n", 0, match.start()) + 1
        m = RE_TIEMPO.match(texto[inicio:])
        return int(m.group(1)) if m else None

    def cerrar(self):
        self._vivo = False
        try:
            self.sock.close()
        except OSError:
            pass
        self.proc.kill()
        self.proc.wait(timeout=10)


@pytest.fixture
def dut(request, imagen_flash):
    """Arranca una placa nueva (flash limpia) por cada test."""
    nombre = request.node.name
    flash = SALIDA / f"{nombre}.bin"
    shutil.copy(imagen_flash, flash)
    d = Dut(_qemu_binario(), flash, SALIDA / f"{nombre}.log")
    yield d
    d.cerrar()
    flash.unlink(missing_ok=True)


@pytest.fixture
def arrancado(dut):
    """Placa arrancada y en NORMAL_MODE."""
    dut.expect(r"\[EST\] INIT -> NORMAL_MODE", timeout=60)
    return dut


# ---------------------------------------------------------------------------
# Métricas para la memoria (latencias de detección y recuperación)
# ---------------------------------------------------------------------------

_METRICAS = {}


@pytest.fixture
def metrica(request):
    def registrar(clave, valor):
        _METRICAS.setdefault(request.node.name, {})[clave] = valor
    return registrar


def pytest_sessionfinish(session, exitstatus):
    if _METRICAS:
        SALIDA.mkdir(exist_ok=True)
        (SALIDA / "metricas.json").write_text(json.dumps(_METRICAS, indent=2), encoding="utf-8")


# ---------------------------------------------------------------------------
# Telemetría
# ---------------------------------------------------------------------------

def crc16_ccitt(datos: bytes) -> int:
    crc = 0xFFFF
    for b in datos:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


RE_TRAMA = re.compile(r"^\$(TLM,(\d+),([A-Z]+),.*)\*([0-9A-F]{4})$", re.M)


def tramas(texto):
    """Devuelve [(seq, tipo, cuerpo, crc_ok)] de las tramas de telemetría del texto."""
    res = []
    for m in RE_TRAMA.finditer(texto):
        cuerpo = m.group(1)
        ok = crc16_ccitt(cuerpo.encode()) == int(m.group(4), 16)
        res.append((int(m.group(2)), m.group(3), cuerpo, ok))
    return res
