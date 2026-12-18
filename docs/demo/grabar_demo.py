"""
Graba una demostración del sistema funcionando en el emulador QEMU.

Arranca el ESP32 emulado, le provoca una serie de averías por el puerto serie
(las mismas órdenes "!inject" que se pueden escribir a mano) y guarda todo lo
que el ESP32 escribe en docs/demo/demo.log. Además apunta, para cada paso, en
qué momento empezó, de modo que generar_gif.py pueda poner un rótulo
explicativo encima de cada parte de la animación.

Uso (desde la carpeta del proyecto, con el firmware ya compilado con
"pio run -e qemu" y la variable QEMU_XTENSA apuntando al emulador):

    python docs/demo/grabar_demo.py
"""

import json
import sys
import time
from pathlib import Path

# Se reutiliza el código de las pruebas automáticas para arrancar QEMU.
CARPETA = Path(__file__).resolve().parent
RAIZ = CARPETA.parent.parent
sys.path.insert(0, str(RAIZ / "tests"))
from conftest import Dut, _combinar_imagen, _qemu_binario  # noqa: E402

# Pasos de la demostración: (rótulo, orden que se envía o None, texto que se
# espera ver antes de pasar al siguiente paso, tiempo máximo de espera).
PASOS = [
    ("Arranque: causa del reinicio, test de arranque (POST) y NORMAL_MODE",
     None, r"n = 3\b", 120),
    ("Avería en el sensor 2: el votador la enmascara y se pasa a DEGRADED_MODE",
     "!inject s2", r"AVISO: sustituir el sensor 2", 30),
    ("Se repara el sensor 2: el sistema vuelve a NORMAL_MODE",
     "!inject s2", r"DEGRADED_MODE -> NORMAL_MODE", 30),
    ("Bit invertido en un cálculo: el dúplex temporal lo detecta y lo corrige",
     "!inject bitflip", r"\[DUP\] discrepancia", 15),
    ("El votador se cuelga: el supervisor lo detecta por los latidos y lo reinicia",
     "!inject votador_cuelga", r"RECOVERY_MODE -> NORMAL_MODE", 30),
    ("Se estropea una de las tres copias del checkpoint",
     "!inject ckpt_corrupto 1", r"\[CKP\] copia 1 corrompida", 15),
    ("Reinicio: se votan las tres copias, se repara la dañada y se continúa la cuenta",
     "!inject reset", r"RECOVERY_MODE -> NORMAL_MODE", 90),
    ("El supervisor se atasca: el watchdog del chip reinicia el ESP32",
     "!inject wdt", r"\[RST\] causa=TASK_WDT", 60),
    ("Tras el reinicio por watchdog, el sistema se recupera solo",
     None, r"RECOVERY_MODE -> NORMAL_MODE", 60),
]


def main():
    salida_log = CARPETA / "demo.log"
    salida_pasos = CARPETA / "demo_pasos.json"
    imagen = CARPETA / "_flash_demo.bin"
    _combinar_imagen(imagen)

    dut = Dut(_qemu_binario(), imagen, salida_log)
    inicio = time.time()
    pasos = []
    try:
        # Se espera a que el ESP32 empiece a escribir antes de contar el tiempo.
        dut.expect(r"Starting STF_P2 system", timeout=120)
        for rotulo, orden, esperado, limite in PASOS:
            with dut._lock:
                posicion = len(dut._buf)
            pasos.append({"rotulo": rotulo, "orden": orden, "posicion": posicion})
            print(f"* {rotulo}")
            if orden:
                time.sleep(1.0)
                dut.write(orden)
            dut.expect(esperado, timeout=limite)
        # Unos segundos más para ver medidas normales al final.
        dut.esperar(3)
    finally:
        dut.cerrar()
        imagen.unlink(missing_ok=True)

    salida_pasos.write_text(json.dumps(pasos, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"Demostración grabada en {time.time() - inicio:.0f} s: {salida_log.name}")


if __name__ == "__main__":
    main()
