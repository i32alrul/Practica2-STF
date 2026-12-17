"""
Parte 3. Recuperación robusta.

  Apartado VII  triple copia del checkpoint con votación bit a bit
  Apartado VIII inyección de fallos: copias corruptas, corte durante el
                guardado, fallos de sensores y tarea irrecuperable
"""


def _esperar_checkpoint(dut):
    dut.expect(r"\[CKP\] guardado muestra=10 seq=1", timeout=30)


def _reiniciar(dut):
    dut.write("!inject reset")
    dut.expect(r"\[RST\] causa=SW", timeout=60)


def test_una_copia_corrupta(arrancado):
    _esperar_checkpoint(arrancado)
    arrancado.write("!inject ckpt_corrupto 1")
    arrancado.expect(r"\[CKP\] copia 1 corrompida")
    _reiniciar(arrancado)
    arrancado.expect(r"\[CKP\] copia 1 invalida")
    arrancado.expect(r"\[CKP\] copias validas=2/3")
    arrancado.expect(r"\[CKP\] voto bit a bit=OK")
    arrancado.expect(r"\[CKP\] reanudando desde muestra 10 \(seq=1\)")
    arrancado.expect(r"\[CKP\] copias reparadas")
    arrancado.expect(r"\[EST\] RECOVERY_MODE -> NORMAL_MODE", timeout=20)


def test_dos_copias_corruptas_en_bits_distintos(arrancado):
    """Con dos copias dañadas en bits distintos el voto sigue reconstruyendo el checkpoint."""
    _esperar_checkpoint(arrancado)
    arrancado.write("!inject ckpt_corrupto 0")
    arrancado.expect(r"\[CKP\] copia 0 corrompida")
    arrancado.write("!inject ckpt_corrupto 2")
    arrancado.expect(r"\[CKP\] copia 2 corrompida")
    _reiniciar(arrancado)
    arrancado.expect(r"\[CKP\] copias validas=1/3")
    arrancado.expect(r"\[CKP\] voto bit a bit=OK")
    arrancado.expect(r"\[CKP\] reanudando desde muestra 10 \(seq=1\)")


def test_tres_copias_corruptas_en_bits_distintos(arrancado):
    """Ninguna copia pasa el CRC, pero el voto bit a bit recupera el original."""
    _esperar_checkpoint(arrancado)
    for copia in (0, 1, 2):
        arrancado.write(f"!inject ckpt_corrupto {copia}")
        arrancado.expect(rf"\[CKP\] copia {copia} corrompida")
    _reiniciar(arrancado)
    arrancado.expect(r"\[CKP\] copias validas=0/3")
    arrancado.expect(r"\[CKP\] voto bit a bit=OK")
    arrancado.expect(r"\[CKP\] reanudando desde muestra 10 \(seq=1\)")


def test_dos_copias_corruptas_en_el_mismo_bit(arrancado):
    """Si dos copias fallan igual el voto da un valor erróneo; el CRC lo detecta y se usa la copia buena."""
    _esperar_checkpoint(arrancado)
    arrancado.write("!inject ckpt_corrupto_mismo")
    arrancado.expect(r"\[CKP\] copia 2 corrompida")
    _reiniciar(arrancado)
    arrancado.expect(r"\[CKP\] copias validas=1/3")
    arrancado.expect(r"\[CKP\] voto bit a bit=FALLO")
    arrancado.expect(r"\[CKP\] se usa la copia valida 0")
    arrancado.expect(r"\[CKP\] reanudando desde muestra 10 \(seq=1\)")


def test_corte_durante_el_guardado(arrancado):
    """Un corte tras escribir solo una copia: las otras dos (anteriores) ganan la votación."""
    _esperar_checkpoint(arrancado)
    arrancado.expect(r"n = 13")
    arrancado.write("!inject ckpt_corte")
    arrancado.expect(r"\[CKP\] corte simulado tras escribir la copia 0 \(seq=2\)")
    arrancado.expect(r"\[RST\] causa=SW", timeout=60)
    arrancado.expect(r"\[CKP\] copias validas=3/3")
    arrancado.expect(r"\[CKP\] voto bit a bit=OK")
    arrancado.expect(r"\[CKP\] reanudando desde muestra 10 \(seq=1\)")
    arrancado.expect(r"\[CKP\] copias reparadas")


def test_dos_sensores_llevan_a_error(arrancado):
    arrancado.write("!inject s1")
    arrancado.write("!inject s2")
    # Según cuándo actúe el comprobador puede pasar antes por DEGRADED_MODE
    arrancado.expect(r"\[EST\] (NORMAL|DEGRADED)_MODE -> ERROR \(fallo critico de sensores\)", timeout=15)
    arrancado.expect(r"Sensor ERROR\. Repare and restart\.", timeout=15)


def test_votador_irrecuperable_lleva_a_error(arrancado):
    """Si el votador sigue colgado tras SUP_MAX_REINICIOS, el sistema pasa a ERROR."""
    arrancado.write("!inject votador_cuelga_siempre")
    for i in (1, 2, 3):
        arrancado.expect(rf"\[SUP\] votador:REINICIO {i}/3", timeout=20)
    arrancado.expect(r"\[SUP\] votador:IRRECUPERABLE", timeout=20)
    arrancado.expect(r"\[EST\] RECOVERY_MODE -> ERROR \(tarea irrecuperable\)")
    arrancado.expect(r"Sensor ERROR\. Repare and restart\.", timeout=15)
