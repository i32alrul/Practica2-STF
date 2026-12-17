"""
Pruebas de la Parte 2: redundancia y checkpointing.

  Apartado IV  dúplex temporal (cada cálculo se hace dos veces y se compara)
  Apartado V   checkpoint periódico en la memoria permanente
  Apartado VI  estado RECOVERY_MODE y reanudación tras un reinicio
  (además)     examen periódico del votador (KAT) y sensores de la P1

Ver test_parte1_deteccion.py para una explicación de cómo leer las pruebas.
"""

import re


def test_duplex_temporal_enmascara_bitflip(arrancado):
    """Si se cambia un bit en uno de los dos cálculos de temperatura, se
    detecta la diferencia y el tercer cálculo da el valor correcto."""
    arrancado.write("!inject bitflip")
    m = arrancado.expect(r"\[DUP\] discrepancia (-?[\d.]+) != (-?[\d.]+), "
                         r"tercer calculo (-?[\d.]+) -> T = (-?[\d.]+)")
    ta, tb, tc, t = (float(x) for x in m.groups())
    assert ta != tb               # los dos primeros cálculos no coincidían
    assert t == ta == tc          # el bueno gana dos contra uno
    # Y el sistema sigue en NORMAL_MODE como si nada.
    arrancado.expect(r"NORMAL_MODE: LSB = \d+")


def test_checkpoint_y_reanudacion_tras_reset(arrancado, metrica):
    """Tras un reinicio, el sistema continúa desde el último checkpoint y
    pierde menos de 10 medidas."""
    # Se esperan dos checkpoints (medidas 10 y 20) y se anota la última medida.
    arrancado.expect(r"\[CKP\] guardado muestra=10 seq=1", timeout=30)
    arrancado.expect(r"\[CKP\] guardado muestra=20 seq=2", timeout=30)
    m = arrancado.expect(r"n = (\d+)")
    ultima = int(m.group(1))

    # Se reinicia el chip.
    arrancado.write("!inject reset")
    arrancado.expect(r"\[RST\] causa=SW", timeout=60)
    # Las tres copias están bien y la votación también.
    arrancado.expect(r"\[CKP\] copias validas=3/3")
    arrancado.expect(r"\[CKP\] voto bit a bit=OK")
    m = arrancado.expect(r"\[CKP\] reanudando desde muestra (\d+) \(seq=(\d+)\)")
    reanuda = int(m.group(1))
    assert reanuda >= 20 and reanuda % 10 == 0     # continúa desde un checkpoint
    arrancado.expect(r"\[EST\] INIT -> RECOVERY_MODE \(reanudacion desde checkpoint\)")
    # La primera medida tras el reinicio (aún en RECOVERY_MODE) sigue la
    # cuenta en lugar de volver a 1.
    m = arrancado.expect(r"_MODE: LSB = \d+ \| T = [\d.]+ C \| n = (\d+)")
    assert int(m.group(1)) == reanuda + 1
    arrancado.expect(r"\[EST\] RECOVERY_MODE -> NORMAL_MODE \(recuperacion completada\)", timeout=20)

    # Medidas perdidas: las que se hicieron después del último checkpoint.
    perdidas = max(0, ultima - reanuda)
    metrica("muestras_perdidas", perdidas)
    assert perdidas < 10                     # como mucho CKPT_CADA_N - 1


def test_kat_detecta_votador_que_calcula_mal(arrancado, metrica):
    """El votador sigue vivo pero calcula mal: el examen periódico lo
    detecta y se arregla reiniciándolo."""
    arrancado.write("!inject votador_error")
    m0 = arrancado.expect(r"\[CMD\] !inject votador_error")
    m1 = arrancado.expect(r"\[KAT\] votador:FALLO", timeout=15)          # suspende el examen
    arrancado.expect(r"\[EST\] NORMAL_MODE -> RECOVERY_MODE \(KAT del votador fallido\)")
    arrancado.expect(r"\[SUP\] votador:REINICIO por KAT")                 # se reinicia
    arrancado.expect(r"\[KAT\] votador:OK", timeout=15)                   # aprueba de nuevo
    m2 = arrancado.expect(r"\[EST\] RECOVERY_MODE -> NORMAL_MODE", timeout=15)
    metrica("latencia_deteccion_ms", arrancado.tiempo_ms(m1) - arrancado.tiempo_ms(m0))
    metrica("tiempo_recuperacion_ms", arrancado.tiempo_ms(m2) - arrancado.tiempo_ms(m1))


def test_sensor_defectuoso_degradado_y_vuelta(arrancado):
    """Con un sensor a 0, el sistema pasa a DEGRADED_MODE y avisa de cuál
    sustituir; al quitar el fallo vuelve a NORMAL_MODE."""
    arrancado.write("!inject s2")     # el sensor 2 deja de funcionar
    arrancado.expect(r"\[EST\] NORMAL_MODE -> DEGRADED_MODE \(falla el sensor 2\)", timeout=15)
    arrancado.expect(r"AVISO: sustituir el sensor 2")
    arrancado.write("!inject s2")     # la misma orden otra vez lo "arregla"
    arrancado.expect(r"\[CMD\] fallo sensor 2 INACTIVO")
    arrancado.expect(r"\[EST\] DEGRADED_MODE -> NORMAL_MODE \(los tres sensores coinciden\)", timeout=15)
