"""
Convierte la demostración grabada (demo.log + demo_pasos.json) en una
animación GIF que imita una ventana de terminal: las líneas van apareciendo
como salieron del ESP32 y, arriba, un rótulo explica qué se está probando.

Uso (después de grabar_demo.py):

    pip install pillow
    python docs/demo/generar_gif.py
"""

import json
import re
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

CARPETA = Path(__file__).resolve().parent
ANCHO, ALTO = 1000, 560
MARGEN = 16
ALTO_ROTULO = 70          # franja superior con la explicación del paso
ALTO_LINEA = 19
LINEAS_VISIBLES = (ALTO - ALTO_ROTULO - 2 * MARGEN) // ALTO_LINEA

# Colores (fondo oscuro, como un terminal)
FONDO = (24, 26, 31)
FONDO_ROTULO = (40, 44, 54)
TEXTO = (200, 204, 212)
GRIS = (120, 126, 138)
AMARILLO = (229, 192, 123)
ROJO = (224, 108, 117)
VERDE = (152, 195, 121)
CIAN = (86, 182, 194)
BLANCO = (240, 240, 240)


def fuente(tamano, negrita=False):
    """Busca una fuente de ancho fijo; si no hay ninguna, usa la de Pillow."""
    nombres = (["consolab.ttf", "DejaVuSansMono-Bold.ttf"] if negrita
               else ["consola.ttf", "DejaVuSansMono.ttf"])
    for n in nombres:
        for carpeta in ("C:/Windows/Fonts", "/usr/share/fonts/truetype/dejavu"):
            p = Path(carpeta) / n
            if p.exists():
                return ImageFont.truetype(str(p), tamano)
    return ImageFont.load_default()


F_TEXTO = fuente(14)
F_ROTULO = fuente(17, negrita=True)
F_PASO = fuente(13)


def interesante(linea):
    """Decide qué líneas se muestran: se omiten los mensajes internos del
    arranque del chip y las tramas de telemetría, que ocuparían la pantalla."""
    if linea.startswith("$TLM"):
        return False
    return bool(re.match(r"^[IWE] \(\d+\)", linea))


def color(linea):
    """Color de cada línea según lo que cuenta."""
    if "[EST]" in linea:
        return CIAN
    if linea.startswith("E ") or "ERROR" in linea:
        return ROJO
    if linea.startswith("W "):
        return AMARILLO
    if "[POST]" in linea or "[CKP]" in linea:
        return VERDE
    return TEXTO


def pausa(linea):
    """Milisegundos que se queda la línea antes de la siguiente: las líneas
    importantes (cambios de estado, detecciones) se quedan más tiempo."""
    if "[EST]" in linea or "[DUP]" in linea or "[RST]" in linea:
        return 1300
    if "[SUP]" in linea or "[CKP]" in linea or "[CMD]" in linea:
        return 700
    return 110


def limpiar(linea):
    """Acorta las líneas quitando el prefijo común de las etiquetas."""
    return linea.replace("STF_P2:", "")


def dibujar(pantalla, rotulo, n_paso, total):
    img = Image.new("RGB", (ANCHO, ALTO), FONDO)
    d = ImageDraw.Draw(img)
    d.rectangle([0, 0, ANCHO, ALTO_ROTULO], fill=FONDO_ROTULO)
    d.text((MARGEN, 12), f"Paso {n_paso} de {total}", font=F_PASO, fill=GRIS)
    d.text((MARGEN, 34), rotulo, font=F_ROTULO, fill=BLANCO)
    y = ALTO_ROTULO + MARGEN
    for texto, col in pantalla[-LINEAS_VISIBLES:]:
        d.text((MARGEN, y), texto[:118], font=F_TEXTO, fill=col)
        y += ALTO_LINEA
    return img


def main():
    log = (CARPETA / "demo.log").read_text(encoding="utf-8")
    pasos = json.loads((CARPETA / "demo_pasos.json").read_text(encoding="utf-8"))

    # Se recorre el registro línea a línea, sabiendo en qué carácter empieza cada una
    # para saber a qué paso de la demostración pertenece.
    eventos = []   # (posición, tipo, contenido)
    pos = 0
    for linea in log.split("\n"):
        eventos.append((pos, "linea", linea))
        pos += len(linea) + 1
    for i, p in enumerate(pasos):
        eventos.append((p["posicion"], "paso", i))
    eventos.sort(key=lambda e: (e[0], 0 if e[1] == "paso" else 1))

    fotogramas, duraciones = [], []
    pantalla, rotulo, n_paso = [], "", 0
    rapidas = 0     # líneas rutinarias aún no dibujadas
    capturas = {}   # nombre de la captura -> número de fotograma
    for _, tipo, dato in eventos:
        if tipo == "paso":
            n_paso = dato + 1
            rotulo = pasos[dato]["rotulo"]
            if pasos[dato]["orden"]:
                # Se muestra la orden como si se acabara de escribir en el monitor.
                pantalla.append(("", TEXTO))
                pantalla.append((f"> {pasos[dato]['orden']}", VERDE))
            fotogramas.append(dibujar(pantalla, rotulo, n_paso, len(pasos)))
            duraciones.append(2200)
            continue
        if not interesante(dato):
            continue
        pantalla.append((limpiar(dato), color(dato)))
        # Las líneas rutinarias se agrupan de cuatro en cuatro en un mismo
        # fotograma, para que el archivo no crezca demasiado.
        rapidas += 1
        if pausa(dato) == 110 and rapidas < 4:
            continue
        rapidas = 0
        fotogramas.append(dibujar(pantalla, rotulo, n_paso, len(pasos)))
        duraciones.append(max(pausa(dato), 450))
        if "RECOVERY_MODE -> NORMAL_MODE" in dato and n_paso == 5:
            capturas["captura_latidos"] = len(fotogramas) - 1
        if "[EST] INIT -> RECOVERY_MODE" in dato and n_paso == 7:
            capturas["captura_checkpoint"] = len(fotogramas) - 1
    duraciones[-1] = 4000

    # Paleta reducida: menos colores, archivo más pequeño.
    # Todos los fotogramas comparten la misma paleta, así el GIF solo guarda
    # lo que cambia de uno a otro.
    base = fotogramas[-1].quantize(colors=24, method=Image.Quantize.MEDIANCUT)
    paleta = [f.quantize(palette=base, dither=Image.Dither.NONE) for f in fotogramas]
    destino = CARPETA / "demo.gif"
    paleta[0].save(destino, save_all=True, append_images=paleta[1:],
                   duration=duraciones, loop=0, optimize=True)
    # Imágenes fijas de dos momentos clave, para el README.
    for nombre, indice in capturas.items():
        fotogramas[indice].save(CARPETA / f"{nombre}.png", optimize=True)
    print(f"{destino.name}: {len(fotogramas)} fotogramas, "
          f"{sum(duraciones) / 1000:.0f} s, {destino.stat().st_size / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
