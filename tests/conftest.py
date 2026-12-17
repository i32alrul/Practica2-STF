"""
Preparativos comunes de las pruebas automáticas (pytest) de la P2.

Qué hacen las pruebas, en pocas palabras:
  1. Arrancan el programa del ESP32 dentro de QEMU, un emulador: un programa
     de ordenador que se comporta como un ESP32 de verdad.
  2. Leen todo lo que el ESP32 escribe por su puerto serie (lo que en la placa
     real saldría por el cable USB).
  3. Le envían órdenes de avería ("!inject ...") por ese mismo puerto.
  4. Comprueban que en lo que escribe aparecen las líneas esperadas
     (por ejemplo, que detecta el fallo y se recupera).

Este archivo lo carga pytest automáticamente antes de las pruebas. Contiene
las piezas que usan todas ellas: cómo preparar la memoria del ESP32
emulado, cómo arrancarlo y cómo hablar con él.

Requisitos:
  - Programa compilado para el emulador:   pio run -e qemu
  - El QEMU de Espressif (qemu-system-xtensa). Se busca en la variable de
    entorno QEMU_XTENSA o, si no está, entre los programas instalados.
  - pip install -r tests/requirements.txt

Cómo se lanzan:
  pytest -v tests
"""

import json         # para guardar las medidas de tiempo en un archivo
import os           # para leer variables de entorno
import re           # expresiones regulares: buscar patrones de texto
import shutil       # copiar archivos y buscar programas instalados
import socket       # conexiones de red (QEMU ofrece el puerto serie por red)
import subprocess   # lanzar otros programas (QEMU, esptool)
import sys
import threading    # hacer dos cosas a la vez (leer el puerto mientras se prueba)
import time
from pathlib import Path   # manejar rutas de archivos

import pytest

# Carpetas importantes:
RAIZ = Path(__file__).resolve().parent.parent           # carpeta del proyecto
BUILD = RAIZ / ".pio" / "build" / "qemu"                # programa compilado para el emulador
SALIDA = Path(__file__).resolve().parent / "_qemu"      # aquí se guardan los registros de cada prueba

# Las líneas del registro del ESP32 empiezan así: "I (12345) ETIQUETA: mensaje".
# La letra es el tipo (I información, W aviso, E error) y el número entre
# paréntesis son los milisegundos desde el arranque. Este patrón lo extrae.
RE_TIEMPO = re.compile(r"^[IWE] \((\d+)\)")


# ---------------------------------------------------------------------------
# Imagen de la memoria del ESP32
# ---------------------------------------------------------------------------

def _qemu_binario():
    """Devuelve la ruta del emulador QEMU, o detiene las pruebas si no está."""
    candidato = os.environ.get("QEMU_XTENSA") or shutil.which("qemu-system-xtensa")
    if not candidato or not Path(candidato).exists():
        pytest.exit("No se encuentra qemu-system-xtensa. Define QEMU_XTENSA o añádelo al PATH.", 2)
    return candidato


def _combinar_imagen(destino: Path):
    """Junta las tres piezas del programa compilado (arranque, tabla de
    particiones y aplicación) en una sola imagen de 4 MB, que es lo que QEMU
    usa como memoria flash del ESP32. Cada pieza va en su dirección."""
    piezas = ["0x1000", str(BUILD / "bootloader.bin"),
              "0x8000", str(BUILD / "partitions.bin"),
              "0x10000", str(BUILD / "firmware.bin")]
    # Si falta alguna pieza es que no se ha compilado.
    for p in piezas[1::2]:
        if not Path(p).exists():
            pytest.exit(f"Falta {p}. Compila antes con: pio run -e qemu", 2)

    # La herramienta esptool cambió la forma de escribir esta orden entre la
    # versión 4 y la 5; se prueba primero la nueva y, si falla, la antigua.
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
    """Prepara la imagen de memoria una sola vez para todas las pruebas."""
    SALIDA.mkdir(exist_ok=True)
    imagen = SALIDA / "flash_base.bin"
    _combinar_imagen(imagen)
    return imagen


# ---------------------------------------------------------------------------
# Dut: el ESP32 emulado ("Device Under Test", el aparato que se prueba)
# ---------------------------------------------------------------------------

class Dut:
    """El ESP32 emulado. Permite esperar a que escriba algo (expect) y
    enviarle órdenes (write)."""

    def __init__(self, qemu, flash: Path, log: Path):
        self.log_path = log
        self._buf = ""                   # todo lo que ha escrito el ESP32 hasta ahora
        self._pos = 0                    # hasta dónde se ha comprobado ya
        self._lock = threading.Lock()    # turno para leer/escribir _buf desde dos hilos
        self._vivo = True

        # Se busca un puerto de red libre en el propio ordenador.
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            puerto = s.getsockname()[1]

        # Se lanza QEMU: un ESP32 sin pantalla, con la imagen de memoria
        # indicada y con su puerto serie disponible en ese puerto de red.
        self.proc = subprocess.Popen(
            [qemu, "-machine", "esp32", "-display", "none", "-monitor", "none",
             "-drive", f"file={flash},if=mtd,format=raw",
             "-serial", f"tcp:127.0.0.1:{puerto},server=on,wait=on"],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
        )

        # Se intenta conectar durante 20 s como mucho (QEMU tarda un poco en abrir el puerto).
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
        # Un "hilo" aparte se encarga de leer continuamente lo que escribe el
        # ESP32, mientras la prueba hace su trabajo.
        self._hilo = threading.Thread(target=self._leer, daemon=True)
        self._hilo.start()

    def _leer(self):
        """Lee sin parar lo que escribe el ESP32: lo guarda en memoria y en
        el archivo de registro de la prueba."""
        with open(self.log_path, "w", encoding="utf-8", newline="\n") as f:
            while self._vivo:
                try:
                    datos = self.sock.recv(4096)
                except socket.timeout:
                    continue          # no ha llegado nada todavía: se sigue esperando
                except OSError:
                    break             # la conexión se ha cerrado
                if not datos:
                    break
                texto = datos.decode("utf-8", errors="replace").replace("\r", "")
                f.write(texto)
                f.flush()
                with self._lock:
                    self._buf += texto

    def expect(self, patron, timeout=30):
        """Espera a que el ESP32 escriba algo que encaje con `patron` (una
        expresión regular), buscando a partir de la última coincidencia.
        Si no aparece en `timeout` segundos, la prueba falla y se muestran
        las últimas líneas recibidas."""
        regex = re.compile(patron)
        limite = time.time() + timeout
        while time.time() < limite:
            with self._lock:
                m = regex.search(self._buf, self._pos)
                if m:
                    self._pos = m.end()   # la siguiente búsqueda empieza después
                    return m
            time.sleep(0.05)
        with self._lock:
            cola = self._buf[self._pos:][-2000:]
        raise AssertionError(f"No aparece {patron!r} en {timeout} s. Últimas líneas:\n{cola}")

    def write(self, linea):
        """Envía una orden al ESP32, terminada en salto de línea (como pulsar Intro)."""
        self.sock.sendall((linea + "\n").encode())

    def esperar(self, segundos):
        """Deja funcionar al ESP32 unos segundos y devuelve todo lo que ha
        escrito desde la última coincidencia."""
        with self._lock:
            inicio = self._pos
        time.sleep(segundos)
        with self._lock:
            self._pos = len(self._buf)
            return self._buf[inicio:]

    @staticmethod
    def tiempo_ms(match):
        """Milisegundos (según el reloj del ESP32) de la línea donde está una
        coincidencia. Sirve para medir cuánto tarda en detectar un fallo."""
        texto = match.string
        inicio = texto.rfind("\n", 0, match.start()) + 1   # principio de esa línea
        m = RE_TIEMPO.match(texto[inicio:])
        return int(m.group(1)) if m else None

    def cerrar(self):
        """Apaga el emulador y cierra la conexión."""
        self._vivo = False
        try:
            self.sock.close()
        except OSError:
            pass
        self.proc.kill()
        self.proc.wait(timeout=10)


@pytest.fixture
def dut(request, imagen_flash):
    """Un ESP32 recién encendido, con la memoria limpia, para cada prueba.
    Cada prueba usa su propia copia de la memoria, así ninguna hereda los
    checkpoints o contadores de otra."""
    nombre = request.node.name
    flash = SALIDA / f"{nombre}.bin"
    shutil.copy(imagen_flash, flash)
    d = Dut(_qemu_binario(), flash, SALIDA / f"{nombre}.log")
    yield d          # aquí se ejecuta la prueba
    d.cerrar()       # y al terminar (pase o falle) se apaga todo
    flash.unlink(missing_ok=True)


@pytest.fixture
def arrancado(dut):
    """Un ESP32 que ya ha terminado de arrancar y está en NORMAL_MODE."""
    dut.expect(r"\[EST\] INIT -> NORMAL_MODE", timeout=60)
    return dut


# ---------------------------------------------------------------------------
# Medidas de tiempo para la memoria de la práctica
# ---------------------------------------------------------------------------

_METRICAS = {}   # medidas recogidas por las pruebas: {prueba: {nombre: valor}}


@pytest.fixture
def metrica(request):
    """Permite a una prueba apuntar una medida (por ejemplo, cuánto tardó en
    detectar un fallo)."""
    def registrar(clave, valor):
        _METRICAS.setdefault(request.node.name, {})[clave] = valor
    return registrar


def pytest_sessionfinish(session, exitstatus):
    """Al terminar todas las pruebas, se guardan las medidas en metricas.json."""
    if _METRICAS:
        SALIDA.mkdir(exist_ok=True)
        (SALIDA / "metricas.json").write_text(json.dumps(_METRICAS, indent=2), encoding="utf-8")


# ---------------------------------------------------------------------------
# Telemetría
# ---------------------------------------------------------------------------

def crc16_ccitt(datos: bytes) -> int:
    """El mismo código de control que calcula el ESP32 (ver src/tmr.c). Las
    pruebas lo recalculan para comprobar que las tramas llegan intactas."""
    crc = 0xFFFF
    for b in datos:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


# Patrón de una trama: "$TLM,<orden>,<tipo>,<datos>*<código de 4 cifras>".
RE_TRAMA = re.compile(r"^\$(TLM,(\d+),([A-Z]+),.*)\*([0-9A-F]{4})$", re.M)


def tramas(texto):
    """Busca todas las tramas de telemetría en un texto. Para cada una
    devuelve (número de orden, tipo, cuerpo, ¿código de control correcto?)."""
    res = []
    for m in RE_TRAMA.finditer(texto):
        cuerpo = m.group(1)
        ok = crc16_ccitt(cuerpo.encode()) == int(m.group(4), 16)
        res.append((int(m.group(2)), m.group(3), cuerpo, ok))
    return res
