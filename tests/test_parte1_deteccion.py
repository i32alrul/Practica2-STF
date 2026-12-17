"""
Parte 1. Detección de fallos de software.

  Apartado I   causa del último reset registrada en NVS
  Apartado II  watchdogs: latidos + supervisor, y watchdog de tareas (TWDT)
  Apartado III telemetría con secuencia y CRC16
  (además)     test de arranque (POST)
"""

from conftest import tramas


def test_post_y_arranque_en_frio(dut):
    """Primer arranque: causa POWERON, POST correcto y NORMAL_MODE con una medida plausible."""
    dut.expect(r"\[RST\] causa=POWERON arranques=1")
    for modulo in ("votador", "comprobador", "crc16", "nvs", "voto_checkpoint"):
        dut.expect(rf"\[POST\] {modulo} OK")
    dut.expect(r"\[POST\] resultado OK")
    dut.expect(r"\[CKP\] sin checkpoint, arranque en frio")
    dut.expect(r"\[EST\] INIT -> NORMAL_MODE \(arranque en frio\)")

    m = dut.expect(r"NORMAL_MODE: LSB = (\d+) \| T = (-?[\d.]+) C")
    assert 200 <= int(m.group(1)) <= 3900       # SENSOR_LSB_MIN / SENSOR_LSB_MAX
    assert 15 < float(m.group(2)) < 35          # unos 25 ºC simulados


def test_causa_de_reset_software(arrancado):
    """Tras un reinicio por software la causa registrada es SW y el contador sube."""
    arrancado.write("!inject reset")
    arrancado.expect(r"\[CMD\] reinicio software")
    arrancado.expect(r"\[RST\] causa=SW arranques=2", timeout=60)


def test_telemetria_secuencia_y_crc(arrancado):
    """Todas las tramas tienen CRC correcto y números de secuencia consecutivos."""
    texto = arrancado.esperar(8)
    t = tramas(texto)
    assert len(t) >= 8, texto
    assert all(ok for _, _, _, ok in t), [c for _, _, c, ok in t if not ok]
    seqs = [s for s, _, _, _ in t]
    assert seqs == list(range(seqs[0], seqs[0] + len(seqs))), seqs
    tipos = {tipo for _, tipo, _, _ in t}
    assert {"MED", "LAT"} <= tipos


def test_telemetria_detecta_trama_corrupta(arrancado):
    """Una trama alterada tras calcular su CRC se detecta en el receptor."""
    arrancado.write("!inject tlm_corrupta")
    arrancado.expect(r"\[TLM\] trama (\d+) corrompida a proposito")
    texto = arrancado.esperar(4)
    t = tramas(texto)
    malas = [c for _, _, c, ok in t if not ok]
    # El aviso del firmware sale antes que la trama: la trama mala está en `texto`
    assert len(malas) == 1, t
    # La corrupción no rompe la secuencia: no se ha perdido ninguna trama
    seqs = [s for s, _, _, _ in t]
    assert seqs == list(range(seqs[0], seqs[0] + len(seqs)))


def test_latido_votador_colgado(arrancado, metrica):
    """El supervisor detecta el votador colgado, lo reinicia y el sistema vuelve a NORMAL."""
    arrancado.write("!inject votador_cuelga")
    m_cuelga = arrancado.expect(r"\[VOT\] votador colgado")
    m_det = arrancado.expect(r"\[SUP\] votador:SIN LATIDO", timeout=20)
    arrancado.expect(r"\[EST\] NORMAL_MODE -> RECOVERY_MODE \(tarea sin latido\)")
    arrancado.expect(r"\[SUP\] votador:REINICIO 1/3")
    arrancado.expect(r"\[SUP\] votador:VIVO", timeout=20)
    m_fin = arrancado.expect(r"\[EST\] RECOVERY_MODE -> NORMAL_MODE \(recuperacion completada\)", timeout=20)
    arrancado.expect(r"NORMAL_MODE: LSB = \d+")

    t0, t1, t2 = (arrancado.tiempo_ms(x) for x in (m_cuelga, m_det, m_fin))
    deteccion, recuperacion = t1 - t0, t2 - t1
    metrica("latencia_deteccion_ms", deteccion)
    metrica("tiempo_recuperacion_ms", recuperacion)
    # HB_TIMEOUT_MS = 3000 más un periodo del supervisor (500 ms) y margen
    assert 2500 <= deteccion <= 4500, deteccion


def test_watchdog_de_tareas(arrancado):
    """Un bucle infinito en el supervisor lo detecta el TWDT y el chip se reinicia."""
    arrancado.write("!inject wdt")
    arrancado.expect(r"\[SUP\] supervisor colgado")
    arrancado.expect(r"Task watchdog got triggered", timeout=30)
    arrancado.expect(r"\[RST\] causa=TASK_WDT arranques=2", timeout=60)
    arrancado.expect(r"\[POST\] resultado OK")
