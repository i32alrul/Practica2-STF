"""
Parte 2. Redundancia y checkpointing.

  Apartado IV  dúplex temporal (cálculo duplicado y comparación)
  Apartado V   checkpoint periódico en NVS con versión, secuencia y CRC
  Apartado VI  máquina de estados con RECOVERY_MODE y reanudación tras reset
  (además)     test de respuesta conocida del votador y sensores (P1)
"""

import re


def test_duplex_temporal_enmascara_bitflip(arrancado):
    """Un bit invertido en uno de los dos cálculos se detecta y el tercero decide."""
    arrancado.write("!inject bitflip")
    m = arrancado.expect(r"\[DUP\] discrepancia (-?[\d.]+) != (-?[\d.]+), "
                         r"tercer calculo (-?[\d.]+) -> T = (-?[\d.]+)")
    ta, tb, tc, t = (float(x) for x in m.groups())
    assert ta != tb
    assert t == ta == tc          # el valor correcto gana 2 a 1
    # El sistema sigue en NORMAL_MODE
    arrancado.expect(r"NORMAL_MODE: LSB = \d+")


def test_checkpoint_y_reanudacion_tras_reset(arrancado, metrica):
    """Tras un reset el sistema reanuda desde el último checkpoint y pierde menos de N muestras."""
    arrancado.expect(r"\[CKP\] guardado muestra=10 seq=1", timeout=30)
    arrancado.expect(r"\[CKP\] guardado muestra=20 seq=2", timeout=30)
    m = arrancado.expect(r"n = (\d+)")
    ultima = int(m.group(1))

    arrancado.write("!inject reset")
    arrancado.expect(r"\[RST\] causa=SW", timeout=60)
    arrancado.expect(r"\[CKP\] copias validas=3/3")
    arrancado.expect(r"\[CKP\] voto bit a bit=OK")
    m = arrancado.expect(r"\[CKP\] reanudando desde muestra (\d+) \(seq=(\d+)\)")
    reanuda = int(m.group(1))
    assert reanuda >= 20 and reanuda % 10 == 0
    arrancado.expect(r"\[EST\] INIT -> RECOVERY_MODE \(reanudacion desde checkpoint\)")
    # La primera medida tras reanudar (todavía en RECOVERY_MODE) continúa el contador
    m = arrancado.expect(r"_MODE: LSB = \d+ \| T = [\d.]+ C \| n = (\d+)")
    assert int(m.group(1)) == reanuda + 1   # no vuelve a 1
    arrancado.expect(r"\[EST\] RECOVERY_MODE -> NORMAL_MODE \(recuperacion completada\)", timeout=20)

    perdidas = max(0, ultima - reanuda)
    metrica("muestras_perdidas", perdidas)
    assert perdidas < 10                     # como mucho CKPT_CADA_N - 1


def test_kat_detecta_votador_que_calcula_mal(arrancado, metrica):
    """El votador sigue vivo pero calcula mal: lo detecta el KAT y se repara reiniciándolo."""
    arrancado.write("!inject votador_error")
    m0 = arrancado.expect(r"\[CMD\] !inject votador_error")
    m1 = arrancado.expect(r"\[KAT\] votador:FALLO", timeout=15)
    arrancado.expect(r"\[EST\] NORMAL_MODE -> RECOVERY_MODE \(KAT del votador fallido\)")
    arrancado.expect(r"\[SUP\] votador:REINICIO por KAT")
    arrancado.expect(r"\[KAT\] votador:OK", timeout=15)
    m2 = arrancado.expect(r"\[EST\] RECOVERY_MODE -> NORMAL_MODE", timeout=15)
    metrica("latencia_deteccion_ms", arrancado.tiempo_ms(m1) - arrancado.tiempo_ms(m0))
    metrica("tiempo_recuperacion_ms", arrancado.tiempo_ms(m2) - arrancado.tiempo_ms(m1))


def test_sensor_defectuoso_degradado_y_vuelta(arrancado):
    """Un sensor a 0 lleva a DEGRADED_MODE con aviso; al quitar el fallo vuelve a NORMAL_MODE."""
    arrancado.write("!inject s2")
    arrancado.expect(r"\[EST\] NORMAL_MODE -> DEGRADED_MODE \(falla el sensor 2\)", timeout=15)
    arrancado.expect(r"AVISO: sustituir el sensor 2")
    arrancado.write("!inject s2")
    arrancado.expect(r"\[CMD\] fallo sensor 2 INACTIVO")
    arrancado.expect(r"\[EST\] DEGRADED_MODE -> NORMAL_MODE \(los tres sensores coinciden\)", timeout=15)
