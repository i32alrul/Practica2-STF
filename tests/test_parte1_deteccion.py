"""
Pruebas de la Parte 1: detección de fallos del programa.

  Apartado I   causa del último reinicio, guardada en la memoria permanente
  Apartado II  watchdogs: latidos + supervisor, y watchdog de tareas (TWDT)
  Apartado III telemetría con número de orden y código de control (CRC16)
  (además)     test de arranque (POST)

Cómo leer estas pruebas:
  - `dut` es un ESP32 recién encendido; `arrancado` es uno que ya está en
    NORMAL_MODE (ver conftest.py).
  - `.write("...")` le envía una orden, como si se escribiera en el Monitor serie.
  - `.expect(r"...")` espera a que escriba una línea concreta; si no aparece
    a tiempo, la prueba falla.
  - `assert condición` comprueba algo; si la condición es falsa, la prueba falla.
  - En los patrones, "\\[" significa un corchete de verdad y "\\d+" un número.
"""

from conftest import tramas


def test_post_y_arranque_en_frio(dut):
    """Primer arranque: causa POWERON, test de arranque correcto y
    NORMAL_MODE con una temperatura razonable."""
    # Acaba de encenderse por primera vez.
    dut.expect(r"\[RST\] causa=POWERON arranques=1")
    # Los cinco exámenes del test de arranque salen bien...
    for modulo in ("votador", "comprobador", "crc16", "nvs", "voto_checkpoint"):
        dut.expect(rf"\[POST\] {modulo} OK")
    dut.expect(r"\[POST\] resultado OK")
    # ...no hay checkpoint previo y pasa a NORMAL_MODE.
    dut.expect(r"\[CKP\] sin checkpoint, arranque en frio")
    dut.expect(r"\[EST\] INIT -> NORMAL_MODE \(arranque en frio\)")

    # La primera medida es razonable: lectura dentro del rango válido y
    # temperatura cercana a los 25 ºC que simula el emulador.
    m = dut.expect(r"NORMAL_MODE: LSB = (\d+) \| T = (-?[\d.]+) C")
    assert 200 <= int(m.group(1)) <= 3900       # SENSOR_LSB_MIN / SENSOR_LSB_MAX
    assert 15 < float(m.group(2)) < 35


def test_causa_de_reset_software(arrancado):
    """Tras un reinicio pedido por el programa, la causa es SW y el contador
    de arranques sube a 2."""
    arrancado.write("!inject reset")
    arrancado.expect(r"\[CMD\] reinicio software")
    arrancado.expect(r"\[RST\] causa=SW arranques=2", timeout=60)


def test_telemetria_secuencia_y_crc(arrancado):
    """Todas las tramas llegan con el código de control correcto y con
    números de orden seguidos, sin saltos."""
    texto = arrancado.esperar(8)           # 8 segundos de funcionamiento
    t = tramas(texto)
    assert len(t) >= 8, texto              # han llegado tramas
    assert all(ok for _, _, _, ok in t), [c for _, _, c, ok in t if not ok]   # todas intactas
    seqs = [s for s, _, _, _ in t]
    assert seqs == list(range(seqs[0], seqs[0] + len(seqs))), seqs           # sin saltos
    tipos = {tipo for _, tipo, _, _ in t}
    assert {"MED", "LAT"} <= tipos         # hay medidas y latidos


def test_telemetria_detecta_trama_corrupta(arrancado):
    """Si una trama se estropea después de calcular su código de control, el
    receptor (esta prueba) lo detecta."""
    arrancado.write("!inject tlm_corrupta")
    arrancado.expect(r"\[TLM\] trama (\d+) corrompida a proposito")
    texto = arrancado.esperar(4)
    t = tramas(texto)
    malas = [c for _, _, c, ok in t if not ok]
    # El aviso del ESP32 sale antes que la trama, así que la trama estropeada
    # está en `texto`: debe haber exactamente una con el código mal.
    assert len(malas) == 1, t
    # La numeración sigue sin saltos: no se ha perdido ninguna trama.
    seqs = [s for s, _, _, _ in t]
    assert seqs == list(range(seqs[0], seqs[0] + len(seqs)))


def test_latido_votador_colgado(arrancado, metrica):
    """El supervisor detecta que el votador ha dejado de latir, lo reinicia y
    el sistema vuelve a NORMAL_MODE. También mide cuánto tarda."""
    arrancado.write("!inject votador_cuelga")
    m_cuelga = arrancado.expect(r"\[VOT\] votador colgado")                       # se cuelga
    m_det = arrancado.expect(r"\[SUP\] votador:SIN LATIDO", timeout=20)           # se detecta
    arrancado.expect(r"\[EST\] NORMAL_MODE -> RECOVERY_MODE \(tarea sin latido\)")
    arrancado.expect(r"\[SUP\] votador:REINICIO 1/3")                             # se reinicia
    arrancado.expect(r"\[SUP\] votador:VIVO", timeout=20)                         # vuelve a latir
    m_fin = arrancado.expect(r"\[EST\] RECOVERY_MODE -> NORMAL_MODE \(recuperacion completada\)", timeout=20)
    arrancado.expect(r"NORMAL_MODE: LSB = \d+")                                   # y sigue midiendo

    # Tiempos según el reloj del propio ESP32.
    t0, t1, t2 = (arrancado.tiempo_ms(x) for x in (m_cuelga, m_det, m_fin))
    deteccion, recuperacion = t1 - t0, t2 - t1
    metrica("latencia_deteccion_ms", deteccion)
    metrica("tiempo_recuperacion_ms", recuperacion)
    # Debe tardar unos 3 s en detectarlo (HB_TIMEOUT_MS) más, como mucho,
    # una revisión del supervisor (0,5 s), con algo de margen.
    assert 2500 <= deteccion <= 4500, deteccion


def test_watchdog_de_tareas(arrancado):
    """Si el propio supervisor se atasca, el watchdog del chip lo detecta,
    reinicia el ESP32 y en el siguiente arranque la causa es TASK_WDT."""
    arrancado.write("!inject wdt")
    arrancado.expect(r"\[SUP\] supervisor colgado")
    arrancado.expect(r"Task watchdog got triggered", timeout=30)
    arrancado.expect(r"\[RST\] causa=TASK_WDT arranques=2", timeout=60)
    arrancado.expect(r"\[POST\] resultado OK")
