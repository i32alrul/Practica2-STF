# Sistema tolerante a fallos con ESP32: TMR y recuperación ante fallos de software

Medida de temperatura con tres termistores y votación mayoritaria (TMR), ampliada con detección de fallos de software, telemetría, checkpointing y tests automáticos que se ejecutan en un emulador del ESP32.

![Montaje del ESP32 con los tres termistores](docs/conexiones.svg)

## Índice

- [Qué hace](#qué-hace)
- [Montaje](#montaje)
- [Arquitectura](#arquitectura)
- [Máquina de estados](#máquina-de-estados)
- [Parte 1. Detección de fallos de software](#parte-1-detección-de-fallos-de-software)
- [Parte 2. Redundancia y checkpointing](#parte-2-redundancia-y-checkpointing)
- [Parte 3. Recuperación robusta](#parte-3-recuperación-robusta)
- [Inyección de fallos por el puerto serie](#inyección-de-fallos-por-el-puerto-serie)
- [Tests automáticos en el emulador](#tests-automáticos-en-el-emulador)
- [Base de la P1: TMR con tres termistores](#base-de-la-p1-tmr-con-tres-termistores)
- [Configuración](#configuración)
- [Compilar y ejecutar](#compilar-y-ejecutar)
- [Estructura del proyecto](#estructura-del-proyecto)

---

## Qué hace

La primera práctica protegía la **medida**: tres termistores, un votador bit a bit y un comprobador que detecta qué sensor falla (TMR).
Esta segunda práctica protege además el **programa y su estado**: detecta que una tarea se cuelga, que calcula mal o que el chip se reinicia, y se recupera sin perder el trabajo hecho.

- **Detecta**: causa del último reinicio, latidos de cada tarea vigilados por un supervisor, watchdog de tareas del sistema (TWDT), tests de respuesta conocida al arrancar (POST) y en marcha (KAT), y telemetría con número de secuencia y CRC16.
- **Repite y guarda**: cálculo duplicado de la temperatura (dúplex temporal) y checkpoint periódico en memoria no volátil (NVS).
- **Recupera**: el checkpoint se guarda en tres copias que se votan bit a bit, la misma idea del votador de la P1. El supervisor reinicia las tareas colgadas y, si no se recuperan, lleva el sistema a `ERROR`.
- **Se prueba solo**: 17 tests de pytest arrancan el firmware en el emulador QEMU de Espressif, inyectan fallos por el puerto serie (`!inject ...`) y comprueban la reacción en el log.

> Todo el desarrollo de la P2 se ha probado en simulación (QEMU). No se ha probado en la placa real.

---

## Montaje

Mismo montaje que la P1; la P2 no necesita nada nuevo, porque la telemetría y las órdenes van por el cable USB.

Cada termistor forma un **divisor de tensión** con una resistencia fija de 10 kΩ. Un extremo va a un GPIO que lo alimenta, el otro a masa (GND), y el punto medio a una entrada del ADC. Al cambiar la temperatura cambia la resistencia del termistor y, con ella, la tensión del punto medio, que es lo que mide el ESP32. El GPIO de alimentación solo se enciende durante la lectura (10 ms) para que el termistor no se caliente por la propia corriente.

```
   GPIO de alimentación
          │
       [ NTC ]   termistor 10 kΩ (β = 3950)
          │
          ├──────────► entrada ADC
          │
       [ 10K ]   resistencia fija (una por termistor, no compartida)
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

## Arquitectura

Siete tareas FreeRTOS: las cuatro de la P1 y tres nuevas.

```mermaid
flowchart LR
    subgraph P1["Tareas de la P1"]
        S["SENSOR"] -- rbuf_votador --> V["VOTADOR"]
        S -- "rbuf_comprobador (cada N)" --> C["COMPROBADOR"]
        V -- "LSB votado" --> M["MONITOR<br/><small>+ dúplex temporal<br/>+ checkpoint</small>"]
        C -- diagnóstico --> M
    end

    SUP["SUPERVISOR<br/><small>latidos + KAT</small>"]
    T["TELEMETRÍA<br/><small>$TLM ... *CRC16</small>"]
    CMD["COMANDOS<br/><small>!inject ...</small>"]
    NVS[("NVS<br/>ck0 · ck1 · ck2")]
    SM(("Máquina<br/>de estados"))

    S & V & C & M & T -. latido .-> SUP
    SUP -. reinicia .-> V
    M -- cada 10 muestras --> NVS
    NVS -- al arrancar --> SM
    SUP -. RECOVERY / NORMAL / ERROR .-> SM
    C -. NORMAL / DEGRADED / ERROR .-> SM
    M & C & SUP & SM -- eventos --> T
    CMD -. fallos .-> S & V & NVS
```

| Tarea | Núcleo | Prioridad | Función |
|:--|:--:|:--:|:--|
| `TASK_SENSOR` | 0 | 0 | Lee los 3 termistores a 1 Hz (P1). Aplica los fallos de sensor inyectados. |
| `TASK_VOTADOR` | 1 | 0 | Mayoría bit a bit con máscara (P1). Puede «colgarse» o «calcular mal» por inyección. |
| `TASK_COMPROBADOR` | 1 | 0 | Rango y discrepancias por parejas cada N = 5 periodos (P1). |
| `TASK_MONITOR` | 1 | 0 | Temperatura con dúplex temporal y checkpoint cada 10 muestras. |
| `TASK_TELEMETRIA` | 1 | 0 | Empaqueta eventos y medidas en tramas con secuencia y CRC16. Latido `LAT` cada segundo. |
| `TASK_SUPERVISOR` | 0 | 2 | Vigila latidos, ejecuta el KAT del votador y reinicia tareas. Vigilado a su vez por el TWDT. |
| `TASK_COMANDOS` | 0 | 1 | Lee órdenes `!inject ...` por UART0 para inyectar fallos. |

---

## Máquina de estados

```mermaid
stateDiagram-v2
    direction LR
    [*] --> INIT
    INIT --> NORMAL_MODE : POST OK, sin checkpoint
    INIT --> RECOVERY_MODE : POST OK, checkpoint recuperado
    INIT --> ERROR : POST fallido
    NORMAL_MODE --> DEGRADED_MODE : falla 1 sensor
    DEGRADED_MODE --> NORMAL_MODE : los 3 coinciden
    NORMAL_MODE --> RECOVERY_MODE : tarea sin latido / KAT fallido
    DEGRADED_MODE --> RECOVERY_MODE : tarea sin latido / KAT fallido
    RECOVERY_MODE --> NORMAL_MODE : todas laten y KAT OK
    NORMAL_MODE --> ERROR : fallo crítico de sensores
    DEGRADED_MODE --> ERROR : fallo crítico de sensores
    RECOVERY_MODE --> ERROR : tarea irrecuperable (3 reinicios)
    ERROR --> [*] : parada controlada
```

| Estado | Qué ocurre | Quién entra en él |
|:--|:--|:--|
| `INIT` | NVS, causa del reinicio, POST, recuperación del checkpoint y arranque de tareas. | arranque |
| `NORMAL_MODE` | Los tres sensores coinciden y todas las tareas laten. LED apagado. | main, comprobador, supervisor |
| `DEGRADED_MODE` | Un sensor falla; el votador lo enmascara y se avisa de cuál sustituir. | comprobador |
| `RECOVERY_MODE` | Se ha reanudado desde un checkpoint o se está reiniciando una tarea. Solo el supervisor saca al sistema de este estado, cuando todas las tareas han latido y el KAT pasa. | main, supervisor |
| `ERROR` | Dos o más sensores fallan o una tarea no se recupera. Se detienen las tareas de la P1 y el supervisor; la telemetría y las órdenes siguen activas. | comprobador, supervisor |

Cada transición queda registrada con su motivo y su marca de tiempo, y se envía por telemetría:

```text
W (5435) STF_P2:main: [EST] NORMAL_MODE -> RECOVERY_MODE (tarea sin latido) t=4670574 us
$TLM,15,EST,NORMAL_MODE,RECOVERY_MODE,KAT del votador fallido*E3F6
```

---

## Parte 1. Detección de fallos de software

### Apartado I. Causa del último reinicio

Al arrancar se lee `esp_reset_reason()`, se guarda en NVS junto con el número de arranques y se imprime:

```text
I (1213) STF_P2:supervision: [RST] causa=POWERON arranques=1
I (1817) STF_P2:supervision: [RST] causa=TASK_WDT arranques=2
```

### Apartado II. Watchdogs

- **Latidos y supervisor** (watchdog propio). Cada tarea vigilada llama a `latido(id)` en cada vuelta de su bucle. Si una tarea no late en `HB_TIMEOUT_MS` = 3 s (tres periodos de muestreo), el supervisor la da por colgada (`[SUP] votador:SIN LATIDO`), pasa a `RECOVERY_MODE` y la reinicia.
- **Watchdog de tareas del sistema (TWDT)**. El supervisor está suscrito al TWDT (`esp_task_wdt_add`) con `CONFIG_ESP_TASK_WDT_PANIC=y` y 5 s de plazo. Si el propio supervisor se cuelga, el TWDT reinicia el chip y el siguiente arranque informa `causa=TASK_WDT`. Así queda vigilado también el vigilante.

### Apartado III. Telemetría con secuencia y CRC16

Va por el mismo cable USB (UART0) que el Monitor:

```text
$TLM,<secuencia>,<tipo>,<datos>*<CRC16>
$TLM,4,MED,2048,25.01,1,NORMAL_MODE*CEAC
```

| Campo | Para qué sirve |
|:--|:--|
| `$` | Inicio de trama: el receptor se resincroniza tras un error. |
| secuencia | Sube de uno en uno: un salto indica una trama perdida. |
| tipo | `MED` medida, `EST` cambio de estado, `EVT` evento, `LAT` latido (uno por segundo). |
| CRC16 | CRC16-CCITT (polinomio 0x1021, valor inicial 0xFFFF) de todo lo que hay entre `$` y `*`. Si no coincide, la trama llegó corrupta. |

### Test de arranque (POST)

Antes de pasar a `NORMAL_MODE` se prueban los módulos con entradas cuya salida se conoce. Si alguno falla, el sistema va a `ERROR`:

```text
[POST] votador OK          votar(0x0A00, 0x0A00, 0x0123) == 0x0A00 · votar(0x0FFF, 0, 0x0FFF) == 0x0FC0
[POST] comprobador OK      (2072,2072,2072) → NORMAL · (2072,2072,0) → sensor 3 · (0,0,2072) → ERROR
[POST] crc16 OK            CRC16("123456789") == 0x29B1
[POST] nvs OK              escribir y leer de vuelta un patrón
[POST] voto_checkpoint OK  tres copias, una dañada → el voto devuelve la buena
[POST] resultado OK
```

Para poder probarlas, la votación y el diagnóstico de la P1 se han movido a funciones puras en [`src/tmr.c`](src/tmr.c) (`tmr_votar`, `tmr_diagnosticar`). Las tareas siguen haciendo lo mismo que en la P1.

---

## Parte 2. Redundancia y checkpointing

### Apartado IV. Dúplex temporal

El monitor calcula cada temperatura dos veces y compara los bits. Si no coinciden (fallo transitorio), hace un tercer cálculo que desempata dos contra uno:

```text
W (3138) STF_P2:task_monitor: [DUP] discrepancia 25.01 != 17.01, tercer calculo 25.01 -> T = 25.01
```

### Apartado V. Checkpoint en NVS

Cada `CKPT_CADA_N` = 10 muestras se guarda el estado:

| Campo | Bytes | Descripción |
|:--|:--:|:--|
| `version` | 2 | `CKPT_VERSION` (detecta formatos antiguos) |
| `seq` | 4 | número de checkpoint |
| `n_muestras` | 4 | muestras procesadas |
| `ultimo_lsb` | 2 | último valor votado |
| `estado` | 1 | estado de la máquina |
| `sensor_defectuoso` | 1 | último diagnóstico |
| `crc` | 2 | CRC16 de todo lo anterior |

### Apartado VI. Reanudación tras un reinicio

Tras un reinicio, `INIT` recupera el checkpoint, restaura el contador y pasa a `RECOVERY_MODE`. El supervisor espera a que todas las tareas hayan latido y vuelve a `NORMAL_MODE`. Como mucho se pierden `CKPT_CADA_N − 1` muestras.

```text
I [CKP] copias validas=3/3
I [CKP] voto bit a bit=OK
I [CKP] reanudando desde muestra 20 (seq=2)
W [EST] INIT -> RECOVERY_MODE (reanudacion desde checkpoint)
W RECOVERY_MODE: LSB = 2048 | T = 25.01 C | n = 21
I [EST] RECOVERY_MODE -> NORMAL_MODE (recuperacion completada)
```

### Test de respuesta conocida en marcha (KAT)

Cada 5 s el supervisor repite el test del votador. Así detecta un votador que sigue vivo pero calcula mal, algo que los latidos no ven, y lo repara reiniciando la tarea.

---

## Parte 3. Recuperación robusta

### Apartado VII. Triple copia votada

El checkpoint se escribe en tres claves de NVS (`ck0`, `ck1`, `ck2`). Al recuperar:

1. Se comprueba el CRC de cada copia → `copias validas=X/3`.
2. Se votan las tres copias bit a bit, byte a byte: `(a & b) | (a & c) | (b & c)`.
3. Si el resultado del voto tiene un CRC válido, se usa. Si no, se usa la copia válida con mayor `seq`.
4. Las copias que no coinciden con lo recuperado se reescriben (*scrubbing*).

| Daño en las copias | CRC válidos | Voto | Resultado |
|:--|:--:|:--:|:--|
| ninguno | 3/3 | OK | reanuda |
| 1 copia | 2/3 | OK | reanuda y repara |
| 2 copias, bits distintos | 1/3 | OK | reanuda y repara |
| 3 copias, bits distintos | 0/3 | OK | reanuda: el voto reconstruye un original que ninguna copia conserva |
| 2 copias, mismo bit | 1/3 | FALLO | el CRC del voto lo detecta y se usa la copia buena |
| corte tras escribir solo la copia 0 | 3/3 | OK | las dos copias anteriores ganan y se reanuda desde el checkpoint previo |

### Apartado VIII. Inyección de fallos y pruebas

Ver la [tabla de órdenes](#inyección-de-fallos-por-el-puerto-serie) y los [resultados de los tests](#tests-automáticos-en-el-emulador).

### Apartado IX. Análisis (datos medidos en el emulador)

| Medida | Valor |
|:--|:--:|
| Latencia de detección de una tarea colgada (latidos) | unos 3,0–3,5 s (`HB_TIMEOUT_MS` = 3 s más el periodo del supervisor) |
| Tiempo de recuperación tras reiniciar la tarea | unos 0,5–1,1 s |
| Latencia de detección de un votador que calcula mal (KAT) | hasta `KAT_PERIODO_MS` = 5 s (5,45 s medido) |
| Muestras perdidas tras un reinicio | como mucho `CKPT_CADA_N` − 1 = 9 (1 en la prueba) |

Los tiempos salen de las marcas del log del firmware en QEMU (`tests/_qemu/metricas.json`). En la placa real pueden variar.

---

## Inyección de fallos por el puerto serie

Se escriben en el Monitor serie, o los envían los tests. Ningún fallo está activo por defecto.

| Orden | Efecto | Reacción esperada |
|:--|:--|:--|
| `!inject s1` / `s2` / `s3` | Activa o desactiva una lectura a 0 en ese sensor | `DEGRADED_MODE` y «sustituir el sensor X» |
| `!inject votador_cuelga` | El votador deja de latir | `SIN LATIDO` → `RECOVERY_MODE` → reinicio → `VIVO` → `NORMAL_MODE` |
| `!inject votador_cuelga_siempre` | Igual, pero no se arregla al reiniciar | 3 reinicios → `IRRECUPERABLE` → `ERROR` |
| `!inject votador_error` | El votador calcula mal | `[KAT] votador:FALLO` → reinicio → `[KAT] votador:OK` |
| `!inject bitflip` | Un bit invertido en el dúplex temporal | `[DUP] discrepancia`, enmascarada |
| `!inject tlm_corrupta` | Se altera la siguiente trama tras calcular su CRC | el receptor detecta el CRC erróneo |
| `!inject ckpt_corrupto <n>` | Daña la copia `n` (0 a 2) del checkpoint | al reiniciar, el voto la corrige |
| `!inject ckpt_corrupto_mismo` | Daña las copias 1 y 2 en el mismo bit | voto `FALLO`, se usa la copia 0 |
| `!inject ckpt_corte` | Corte de alimentación en mitad de un guardado | reanuda desde el checkpoint anterior |
| `!inject wdt` | Bucle infinito en el supervisor | TWDT → reinicio → `causa=TASK_WDT` |
| `!inject reset` | Reinicio por software | `causa=SW`, reanuda desde el checkpoint |
| `!ckpt` / `!borrar_ckpt` | Guarda ahora / borra el checkpoint | — |
| `!clear` / `!status` | Quita todos los fallos / muestra estado, fallos y muestras | — |

---

## Tests automáticos en el emulador

Los tests de [`tests/`](tests) usan pytest. Cada test arranca el firmware en QEMU con una flash limpia, se conecta a su puerto serie, envía órdenes y espera las líneas del log (`dut.expect(...)`), como se haría con la placa conectada por USB.

QEMU no emula el ADC del ESP32, así que el entorno `qemu` compila el mismo firmware con `-DSTF_SIM_SENSORES`: los tres sensores leen unos 25 ºC (2072 ± 8 LSB) y todo lo demás es idéntico a la placa real.

| Parte | Test | Comprueba |
|:--:|:--|:--|
| 1 | `test_post_y_arranque_en_frio` | `causa=POWERON`, POST completo, `INIT → NORMAL_MODE`, medida plausible |
| 1 | `test_causa_de_reset_software` | `causa=SW` y contador de arranques |
| 1 | `test_telemetria_secuencia_y_crc` | todas las tramas con CRC correcto y secuencia sin huecos |
| 1 | `test_telemetria_detecta_trama_corrupta` | una trama alterada se detecta por CRC |
| 1 | `test_latido_votador_colgado` | detección por latidos, reinicio y vuelta a `NORMAL_MODE` (mide latencias) |
| 1 | `test_watchdog_de_tareas` | el TWDT reinicia el chip y se registra `causa=TASK_WDT` |
| 2 | `test_duplex_temporal_enmascara_bitflip` | el tercer cálculo enmascara el bit invertido |
| 2 | `test_checkpoint_y_reanudacion_tras_reset` | reanuda desde el checkpoint, el contador continúa y se pierden menos de 10 muestras |
| 2 | `test_kat_detecta_votador_que_calcula_mal` | KAT fallido → reinicio → KAT OK |
| 2 | `test_sensor_defectuoso_degradado_y_vuelta` | `DEGRADED_MODE` con aviso y vuelta a `NORMAL_MODE` |
| 3 | `test_una_copia_corrupta` | 2/3 válidas, voto OK, copias reparadas |
| 3 | `test_dos_copias_corruptas_en_bits_distintos` | 1/3 válidas, voto OK |
| 3 | `test_tres_copias_corruptas_en_bits_distintos` | 0/3 válidas, voto OK |
| 3 | `test_dos_copias_corruptas_en_el_mismo_bit` | voto FALLO detectado por CRC, se usa la copia buena |
| 3 | `test_corte_durante_el_guardado` | reanuda desde el checkpoint anterior |
| 3 | `test_dos_sensores_llevan_a_error` | dos sensores a 0 → `ERROR` |
| 3 | `test_votador_irrecuperable_lleva_a_error` | 3 reinicios fallidos → `ERROR` |

Resultado: **17 de 17 tests superados** en QEMU (`esp_develop_9.2.2_20261109`), en unos 3,5 minutos.

Cada test deja su log completo en `tests/_qemu/<test>.log`, útil como captura para la memoria, y las latencias medidas en `tests/_qemu/metricas.json`.

### Cómo ejecutarlos

1. Instalar PlatformIO y las dependencias de los tests:
   ```bash
   pip install platformio -r tests/requirements.txt
   ```
2. Descargar el QEMU de Espressif para tu sistema desde sus [releases](https://github.com/espressif/qemu/releases) (`qemu-xtensa-softmmu-...`), descomprimirlo e indicar dónde está:
   ```powershell
   $env:QEMU_XTENSA = "C:\ruta\qemu\bin\qemu-system-xtensa.exe"
   ```
   ```bash
   export QEMU_XTENSA=/ruta/qemu/bin/qemu-system-xtensa
   ```
3. Compilar para el emulador y lanzar los tests desde la carpeta del proyecto:
   ```bash
   pio run -e qemu
   pytest -v tests
   ```

Si `pio` o `pytest` no se reconocen como comandos, están instalados en un entorno virtual de Python que no está activado: actívalo (`venv\Scripts\Activate.ps1` en Windows) o llámalos con su ruta completa (`venv\Scripts\pio.exe`, `venv\Scripts\python.exe -m pytest`).

En Windows, ESP-IDF falla con rutas largas: clona el repositorio en una ruta corta, por ejemplo `C:\stf\Practica2-STF`.

### Ejecutar el firmware a mano en QEMU

```bash
pio run -e qemu
python -m esptool --chip esp32 merge-bin -o flash.bin --pad-to-size 4MB \
    0x1000 .pio/build/qemu/bootloader.bin 0x8000 .pio/build/qemu/partitions.bin 0x10000 .pio/build/qemu/firmware.bin
qemu-system-xtensa -nographic -machine esp32 -drive file=flash.bin,if=mtd,format=raw
```

Las órdenes `!inject ...` se pueden escribir directamente en esa consola. Para salir: `Ctrl+A` y después `X`.

### Wokwi (opcional, no verificado)

Se incluyen [`diagram.json`](diagram.json) y [`wokwi.toml`](wokwi.toml) para simular en Wokwi el firmware de la placa real (`pio run -e esp32dev`, con ADC), con tres módulos NTC alimentados desde GPIO25, GPIO15 y GPIO26. No se han probado, porque Wokwi necesita cuenta y token. Además, el módulo NTC de Wokwi podría tener el termistor en el lado contrario del divisor respecto al montaje de la P1; en ese caso las temperaturas alejadas de 25 ºC saldrían invertidas.

---

## Base de la P1: TMR con tres termistores

Lo que la P2 reutiliza sin cambios funcionales:

- **Votador**, mayoría bit a bit con máscara: `V = ((a & b) | (a & c) | (b & c)) & 0x0FC0`. Se votan los 6 bits más significativos de los 12 del ADC.
- **Comprobador**: primero el rango válido (`[200, 3900]` LSB) y después las discrepancias por parejas: `dXY = ((x ^ y) & mask) != 0`.

| Fuera de rango | d12 | d13 | d23 | Diagnóstico | Estado |
|:--:|:--:|:--:|:--:|:--|:--:|
| ninguno | no | no | no | Todo correcto | `NORMAL_MODE` |
| ninguno | sí | sí | no | Falla el sensor 1 | `DEGRADED_MODE` |
| ninguno | sí | no | sí | Falla el sensor 2 | `DEGRADED_MODE` |
| ninguno | no | sí | sí | Falla el sensor 3 | `DEGRADED_MODE` |
| ninguno | sí | sí | sí | Discrepan los tres | `ERROR` |
| 1 sensor | — | — | — | Ese sensor, si los otros dos coinciden | `DEGRADED_MODE` |
| 2 o más | — | — | — | Fallo crítico | `ERROR` |

«sí» significa que esa pareja de sensores discrepa.

- **Alimentación por GPIO**: cada termistor solo está encendido durante la lectura (10 ms).

---

## Configuración

En [`include/config.h`](include/config.h) y [`sdkconfig.defaults`](sdkconfig.defaults):

| Parámetro | Valor | Descripción |
|:--|:--:|:--|
| `VOTADOR_MASK` | `0x0FC0` | Bits que participan en la votación y la comparación |
| `SENSOR_LSB_MIN` / `MAX` | `200` / `3900` | Rango válido de lectura del ADC |
| Frecuencia / `N` | `1 Hz` / `5` | Muestreo y periodos entre diagnósticos |
| `HB_TIMEOUT_MS` | `3000` | Tiempo sin latido para dar una tarea por colgada |
| `SUP_PERIODO_MS` | `500` | Periodo de revisión del supervisor |
| `SUP_MAX_REINICIOS` | `3` | Reinicios de una tarea antes de pasar a `ERROR` |
| `KAT_PERIODO_MS` | `5000` | Periodo del test de respuesta conocida del votador |
| `CKPT_CADA_N` | `10` | Muestras entre checkpoints |
| `CONFIG_ESP_TASK_WDT_TIMEOUT_S` | `5` | Plazo del watchdog de tareas (con panic y reinicio) |

---

## Compilar y ejecutar

| Entorno | Para qué | Sensores |
|:--|:--|:--|
| `esp32dev` | Placa real (o Wokwi) | ADC real |
| `qemu` | Emulador QEMU y tests | simulados (`STF_SIM_SENSORES`) |

```bash
pio run -e esp32dev               # compilar para la placa
pio run -e esp32dev -t upload     # grabar en la placa
pio device monitor                # monitor serie (115200 baudios)

pio run -e qemu && pytest -v tests   # compilar para el emulador y probar
```

---

## Estructura del proyecto

```
Practica2-STF/
├── platformio.ini            # Entornos esp32dev (placa) y qemu (emulador)
├── sdkconfig.defaults        # Watchdog de tareas con panic y reinicio
├── diagram.json, wokwi.toml  # Simulación en Wokwi (opcional, no verificada)
├── docs/conexiones.svg       # Esquema de montaje
├── include/
│   ├── config.h              # Pines, estados, umbrales y parámetros de tareas
│   ├── system.h              # Máquina de estados y tareas (framework de la asignatura)
│   ├── therm.h               # Driver del termistor (P1)
│   ├── tmr.h                 # Votación, diagnóstico y CRC16 como funciones puras
│   ├── supervision.h         # Latidos, estados con motivo, causa del reinicio, POST y KAT
│   ├── checkpoint.h          # Checkpoint con triple copia votada
│   ├── telemetria.h          # Tramas $TLM con secuencia y CRC16
│   └── fallos.h              # Interruptores de inyección de fallos
├── src/
│   ├── main.c                # Máquina de estados INIT/NORMAL/DEGRADED/RECOVERY/ERROR
│   ├── system.c, therm.c     # Framework y termistor (therm.c con sensores simulados para QEMU)
│   ├── task_sensor.c         # Muestreo (P1) + latido + fallos de sensor
│   ├── task_votador.c        # Votación (P1) + latido + cuelgue inyectable
│   ├── task_comprobador.c    # Diagnóstico (P1) + latido
│   ├── task_monitor.c        # Salida + dúplex temporal + checkpoint
│   ├── task_telemetria.c     # Telemetría
│   ├── task_supervisor.c     # Latidos, KAT, reinicio de tareas, TWDT
│   ├── task_comandos.c       # Órdenes !inject por UART0
│   └── tmr.c, supervision.c, checkpoint.c, fallos.c
└── tests/
    ├── conftest.py           # Arranca QEMU, objeto Dut con expect()/write(), CRC16
    ├── test_parte1_deteccion.py
    ├── test_parte2_checkpoint.py
    ├── test_parte3_recuperacion.py
    └── requirements.txt
```

---

Práctica 2 de **Sistemas Tolerantes a Fallos (STF)**, Universidad de Córdoba.
Desarrollo de la práctica: Lucía Alba Rueda y Alejandro Gómez Amaro.
Framework base de máquina de estados y tareas (`system.c`/`system.h`): Dr. Fernando León.
