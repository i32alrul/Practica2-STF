# Sistema tolerante a fallos con ESP32: TMR y recuperación ante fallos de software

**Autores:** Lucía Alba Rueda y Alejandro Gómez Amaro

![Demostración: averías provocadas y recuperación del sistema en el emulador](docs/demo/demo.gif)

## Índice

- [Introducción](#introducción)
- [Resumen del proyecto](#resumen-del-proyecto)
- [Demostración](#demostración)
- [Montaje](#montaje)
- [Organización del código](#organización-del-código)
- [Compilar, ejecutar y probar](#compilar-ejecutar-y-probar)
- [Documentación técnica](#documentación-técnica)

---

## Introducción

Un sistema embebido que mide una magnitud física y actúa en consecuencia (un termostato, el control de un motor, un equipo médico) tiene que seguir dando resultados correctos aunque algo falle. Y algo acabará fallando: los sensores se degradan o se desconectan, una radiación o una interferencia invierte un bit de la memoria, un error de programación deja una tarea atascada en un bucle, o se va la luz a mitad de una operación. La **tolerancia a fallos** estudia cómo diseñar el sistema para que esos fallos no se conviertan en averías visibles: detectarlos, impedir que se propaguen y recuperarse, a ser posible sin intervención humana.

La herramienta básica es la **redundancia**, que puede ser de varios tipos:

- **Física (hardware)**: varios componentes que hacen lo mismo.
- **Temporal**: repetir un cálculo.
- **De información**: códigos de control como el CRC.
- **De software**: comprobaciones y pruebas con respuesta conocida.

La Práctica 1 aplicó redundancia física a la **medida**: tres termistores y un votador mayoritario (TMR, *Triple Modular Redundancy*), de modo que la avería de un sensor queda enmascarada por los otros dos. Pero un sistema con sensores triplicados sigue siendo frágil si el **programa** que los lee puede colgarse, calcular mal o perder su estado al reiniciarse. Esta segunda práctica extiende la tolerancia a fallos al software y al estado del sistema.

## Resumen del proyecto

El sistema mide temperatura con tres termistores conectados a un ESP32 y aplica, en capas, las técnicas clásicas de tolerancia a fallos:

| Fase | Qué se hace | Técnica |
|:--|:--|:--|
| **Detección** | Saber por qué se reinició el chip | Causa del reinicio guardada en memoria no volátil (NVS) |
| | Saber si una tarea se ha colgado | Latidos (*heartbeats*) vigilados por un supervisor |
| | Saber si el propio supervisor se ha colgado | Watchdog de tareas del chip (TWDT) |
| | Saber si un módulo calcula mal | Tests con respuesta conocida al arrancar (POST) y en marcha (KAT) |
| | Saber si un mensaje llega dañado o se pierde | Telemetría con número de secuencia y CRC16 |
| **Enmascaramiento** | Un sensor averiado no altera la medida | Votación TMR bit a bit (P1) |
| | Un bit invertido no altera un cálculo | Dúplex temporal: el cálculo se hace dos veces y se desempata con un tercero |
| **Recuperación** | No perder el trabajo hecho al reiniciarse | Checkpoint periódico en NVS |
| | El propio checkpoint puede dañarse | Tres copias votadas bit a bit, con CRC y reparación de las copias dañadas |
| | Una tarea colgada | El supervisor la reinicia; si no se recupera tras 3 intentos, parada segura |

El sistema funciona con una **máquina de estados**:

- **`NORMAL_MODE`**: todo funciona correctamente.
- **`DEGRADED_MODE`**: un sensor ha fallado, pero los otros dos permiten seguir midiendo.
- **`RECOVERY_MODE`**: el sistema se está recuperando de un fallo.
- **`ERROR`**: no se puede seguir funcionando con seguridad, así que el sistema se detiene de forma controlada.

Para poder demostrar todo esto sin esperar a que ocurran averías reales, el firmware acepta **órdenes de inyección de fallos** por el puerto serie (`!inject ...`). Además, **17 pruebas automáticas** arrancan el firmware en el emulador QEMU del ESP32, provocan cada avería y comprueban la reacción. Las 17 pasan.

Todo el desarrollo de la P2 se ha verificado en el emulador. No se ha probado en la placa real.

---

## Demostración

La animación del principio es una sesión real del firmware en el emulador. En ella se provocan, una tras otra, las averías que el sistema debe tolerar:

1. Arranque: causa del reinicio, test de arranque (POST) y paso a `NORMAL_MODE`.
2. Avería del sensor 2: el votador la enmascara y el sistema pasa a `DEGRADED_MODE` avisando de qué sensor sustituir. Al repararlo, vuelve a `NORMAL_MODE`.
3. Bit invertido en un cálculo: el dúplex temporal lo detecta y lo corrige.
4. Votador colgado: el supervisor lo detecta porque deja de latir, lo reinicia y el sistema se recupera en menos de un segundo.
5. Se daña una de las tres copias del checkpoint y se reinicia el chip: el voto de las copias recupera el estado, se repara la copia dañada y la cuenta de medidas continúa donde iba.
6. El supervisor se atasca: el watchdog del chip reinicia el ESP32, que se recupera solo desde el checkpoint.

| Recuperación de una tarea colgada | Recuperación del checkpoint tras un reinicio |
|:--:|:--:|
| ![Supervisor detectando y reiniciando el votador](docs/demo/captura_latidos.png) | ![Voto de las tres copias del checkpoint](docs/demo/captura_checkpoint.png) |

El registro completo de la sesión está en [`docs/demo/demo.log`](docs/demo/demo.log). La demostración se puede repetir con [`docs/demo/grabar_demo.py`](docs/demo/grabar_demo.py), y la animación se regenera con [`docs/demo/generar_gif.py`](docs/demo/generar_gif.py).

---

## Montaje

| Esquema de conexiones | Ilustración del montaje |
|:--:|:--:|
| ![Esquema de conexiones del ESP32 con los tres termistores](docs/conexiones.svg) | <img src="docs/montaje.jpg" alt="Ilustración del montaje en protoboard" width="420"> |

*La imagen de la derecha es una ilustración generada por ordenador a partir del esquema, no una fotografía del montaje real.*

Mismo montaje que la P1. La P2 no necesita nada nuevo, porque la telemetría y las órdenes van por el cable USB.

Cada termistor forma un **divisor de tensión** con una resistencia fija de 10 kΩ. Un extremo va a un GPIO que lo alimenta, el otro a masa (GND), y el punto medio a una entrada del ADC. Al cambiar la temperatura cambia la resistencia del termistor y, con ella, la tensión del punto medio, que es lo que mide el ESP32. El GPIO de alimentación solo se enciende durante la lectura (10 ms) para que el termistor no se caliente por la propia corriente.

```
   GPIO de alimentación
          │
       [ NTC ]   termistor 10 kΩ (β = 3950)
          │
          ├──────────► entrada ADC
          │
       [ 10K ]   resistencia fija (una por termistor)
          │
         GND
```

| Termistor | Entrada ADC | Canal | GPIO de alimentación |
|:--:|:--:|:--:|:--:|
| T1 | `GPIO34` (D34) | `ADC1_CH6` | `GPIO25` (D25) |
| T2 | `GPIO35` (D35) | `ADC1_CH7` | `GPIO15` (D15) |
| T3 | `GPIO32` (D32) | `ADC1_CH4` | `GPIO26` (D26) |
| LED de estado | — | — | `GPIO2` (LED de la placa, encendido fuera de `NORMAL_MODE`) |

La posición de los pines del dibujo corresponde a la placa ESP32 DevKit V1 de 30 pines. En otras placas los pines están en otro sitio, pero los números de GPIO son los mismos.

---

## Organización del código

Todo el código está comentado en lenguaje sencillo, pensado para que se entienda sin experiencia previa en programación. [`include/config.h`](include/config.h) empieza con un pequeño glosario de los términos que se usan.

```
Practica2-STF/
├── platformio.ini            # Entornos esp32dev (placa) y qemu (emulador)
├── sdkconfig.defaults        # Watchdog de tareas con panic y reinicio
├── diagram.json, wokwi.toml  # Simulación en Wokwi (opcional, no verificada)
├── include/
│   ├── config.h              # Pines, estados, umbrales y parámetros de tareas
│   ├── system.h              # Máquina de estados y tareas (framework de la asignatura)
│   ├── therm.h               # Driver del termistor (P1)
│   ├── tmr.h                 # Votación, diagnóstico y CRC16
│   ├── supervision.h         # Latidos, estados, causa del reinicio, POST y KAT
│   ├── checkpoint.h          # Checkpoint con triple copia votada
│   ├── telemetria.h          # Tramas $TLM con secuencia y CRC16
│   └── fallos.h              # Interruptores de inyección de fallos
├── src/
│   ├── main.c                # Máquina de estados INIT/NORMAL/DEGRADED/RECOVERY/ERROR
│   ├── system.c, therm.c     # Framework y termistor (con sensores simulados para QEMU)
│   ├── task_sensor.c         # Muestreo de los tres termistores
│   ├── task_votador.c        # Votación TMR
│   ├── task_comprobador.c    # Diagnóstico de sensores
│   ├── task_monitor.c        # Temperatura con dúplex temporal y checkpoint
│   ├── task_telemetria.c     # Telemetría
│   ├── task_supervisor.c     # Latidos, KAT, reinicio de tareas, TWDT
│   ├── task_comandos.c       # Órdenes !inject por el puerto serie
│   └── tmr.c, supervision.c, checkpoint.c, fallos.c
├── tests/                    # 17 pruebas automáticas en el emulador (pytest)
└── docs/
    ├── documentacion_tecnica.md   # Módulos, API, protocolos, estados y datos
    ├── conexiones.svg             # Esquema de montaje
    ├── montaje.jpg                # Ilustración del montaje en protoboard
    └── demo/                      # Demostración: animación, capturas, log y scripts
```

---

## Compilar, ejecutar y probar

Hace falta [PlatformIO](https://platformio.org/) y, para las pruebas en el emulador, Python con pytest y el [QEMU de Espressif](https://github.com/espressif/qemu/releases) (`qemu-xtensa-softmmu-...`).

```bash
pip install platformio -r tests/requirements.txt
```

**En la placa real:**

```bash
pio run -e esp32dev -t upload     # compilar y grabar
pio device monitor                # ver la salida (115200 baudios) y escribir órdenes
```

**Pruebas automáticas en el emulador:**

```powershell
$env:QEMU_XTENSA = "C:\ruta\qemu\bin\qemu-system-xtensa.exe"   # Windows
```

```bash
export QEMU_XTENSA=/ruta/qemu/bin/qemu-system-xtensa          # Linux / macOS
pio run -e qemu
pytest -v tests
```

Cada prueba deja su registro en `tests/_qemu/<prueba>.log` y los tiempos medidos en `tests/_qemu/metricas.json`.

**El emulador a mano**, escribiendo órdenes como en la placa:

```bash
pio run -e qemu
python -m esptool --chip esp32 merge-bin -o flash.bin --pad-to-size 4MB \
    0x1000 .pio/build/qemu/bootloader.bin 0x8000 .pio/build/qemu/partitions.bin 0x10000 .pio/build/qemu/firmware.bin
qemu-system-xtensa -machine esp32 -display none -drive file=flash.bin,if=mtd,format=raw \
    -serial tcp:127.0.0.1:5555,server=on,wait=on
# en otra terminal:
pio device monitor -p socket://127.0.0.1:5555 --echo
```

Algunas órdenes para probar: `!inject s2`, `!inject bitflip`, `!inject votador_cuelga`, `!inject reset`, `!inject wdt`, `!status`, `!clear`. La lista completa está en la [documentación técnica](docs/documentacion_tecnica.md#5-protocolo-de-órdenes-e-inyección-de-fallos).

**Problemas habituales:**

- **Rutas largas en Windows:** ESP-IDF falla con rutas largas. Si ocurre, clona el repositorio en una ruta corta, por ejemplo `C:\stf\Practica2-STF`.
- **`pio` o `pytest` no se reconocen:** están instalados en un entorno virtual de Python sin activar. Actívalo o llámalos con su ruta completa.

---

## Documentación técnica

La descripción detallada está en [`docs/documentacion_tecnica.md`](docs/documentacion_tecnica.md):

1. Arquitectura: tareas, núcleos, prioridades y comunicación.
2. Máquina de estados: estados, transiciones y quién las provoca.
3. Módulos y API de cada archivo.
4. Protocolo de telemetría: formato de trama, tipos y eventos.
5. Protocolo de órdenes e inyección de fallos.
6. Modelos de datos: mensajes entre tareas, checkpoint, NVS y máscara de fallos.
7. Mecanismos de tolerancia a fallos: detección, contención y recuperación de cada fallo.
8. Parámetros de configuración.
9. Verificación: pruebas y tiempos medidos.

---

Práctica 2 de **Sistemas Tolerantes a Fallos (STF)**, Universidad de Córdoba.
Framework base de máquina de estados y tareas (`system.c`/`system.h`): Dr. Fernando León.
