<div align="center">

# 🛡️ Sistema Tolerante a Fallos: TMR + recuperación ante fallos de software

### Práctica 2 · ESP32 + FreeRTOS · telemetría, watchdogs, checkpointing y tests automáticos en emulador

![ESP32](https://img.shields.io/badge/ESP32-DevKit-E7352C?style=for-the-badge&logo=espressif&logoColor=white)
![ESP-IDF](https://img.shields.io/badge/ESP--IDF-5.4-red?style=for-the-badge&logo=espressif&logoColor=white)
![FreeRTOS](https://img.shields.io/badge/FreeRTOS-RTOS-2E7D32?style=for-the-badge)
![PlatformIO](https://img.shields.io/badge/PlatformIO-build-F5822A?style=for-the-badge&logo=platformio&logoColor=white)
![pytest](https://img.shields.io/badge/pytest-17%20tests-0A9EDC?style=for-the-badge&logo=pytest&logoColor=white)
![QEMU](https://img.shields.io/badge/QEMU-emulador-FF6600?style=for-the-badge&logo=qemu&logoColor=white)
![License](https://img.shields.io/badge/licencia-GPL--3.0-blue?style=for-the-badge)

*Práctica de **Sistemas Tolerantes a Fallos (STF)** · Universidad de Córdoba*

</div>

---

## 📖 Índice

- [¿Qué hace?](#-qué-hace)
- [Arquitectura](#️-arquitectura)
- [Máquina de estados](#-máquina-de-estados)
- [Parte 1 · Detección de fallos de software](#-parte-1--detección-de-fallos-de-software)
- [Parte 2 · Redundancia y checkpointing](#-parte-2--redundancia-y-checkpointing)
- [Parte 3 · Recuperación robusta](#-parte-3--recuperación-robusta)
- [Inyección de fallos por el puerto serie](#-inyección-de-fallos-por-el-puerto-serie)
- [Tests automáticos en el emulador](#-tests-automáticos-en-el-emulador)
- [Base de la P1: TMR con tres termistores](#️-base-de-la-p1-tmr-con-tres-termistores)
- [Hardware](#-hardware)
- [Configuración](#️-configuración)
- [Compilar y ejecutar](#-compilar-y-ejecutar)
- [Estructura del proyecto](#-estructura-del-proyecto)
- [Créditos](#-créditos)

---

## 🎯 ¿Qué hace?

La **P1** protegía la *medida*: tres termistores, un votador bit a bit y un comprobador que detecta qué sensor falla (TMR).
La **P2** protege además el *programa y su estado*: detecta que una tarea se cuelga, calcula mal o que el chip se reinicia, y se recupera sin perder el trabajo hecho.

- 🔍 **Detecta**: causa del último reset, latidos de cada tarea vigilados por un supervisor, watchdog de tareas del sistema (TWDT), tests de respuesta conocida al arrancar (POST) y en marcha (KAT), y telemetría con **secuencia + CRC16**.
- 🔁 **Repite y guarda**: cálculo duplicado de la temperatura (dúplex temporal) y **checkpoint** periódico en memoria no volátil (NVS).
- 🗳️ **Recupera**: el checkpoint se guarda en **tres copias** que se votan bit a bit (la misma idea del votador de la P1); el supervisor reinicia las tareas colgadas y, si no se recuperan, lleva el sistema a `ERROR`.
- 🧪 **Se prueba solo**: 17 tests de **pytest** arrancan el firmware en el emulador **QEMU** de Espressif, inyectan fallos por el puerto serie (`!inject ...`) y comprueban el log.

> ℹ️ Todo el desarrollo de la P2 se ha probado **en simulación** (QEMU). No se ha probado en la placa real.

---

## 🏗️ Arquitectura

Siete tareas FreeRTOS. Las cuatro de la P1 (en gris) más tres nuevas:

```mermaid
flowchart LR
    subgraph P1["Tareas de la P1"]
        S["🌡️ SENSOR"] -- rbuf_votador --> V["🗳️ VOTADOR"]
        S -- "rbuf_comprobador (cada N)" --> C["🔍 COMPROBADOR"]
        V -- "LSB votado" --> M["🖥️ MONITOR<br/><small>+ dúplex temporal<br/>+ checkpoint</small>"]
        C -- diagnóstico --> M
    end

    SUP["🐕 SUPERVISOR<br/><small>latidos + KAT</small>"]
    T["📡 TELEMETRÍA<br/><small>$TLM ... *CRC16</small>"]
    CMD["⌨️ COMANDOS<br/><small>!inject ...</small>"]
    NVS[("💾 NVS<br/>ck0 · ck1 · ck2")]
    SM(("🧠 Máquina<br/>de estados"))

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
| `TASK_COMPROBADOR` | 1 | 0 | Rango + discrepancias por parejas cada N = 5 periodos (P1). |
| `TASK_MONITOR` | 1 | 0 | Temperatura con **dúplex temporal** y **checkpoint** cada 10 muestras. |
| `TASK_TELEMETRIA` | 1 | 0 | Empaqueta eventos y medidas en tramas con secuencia y CRC16. Latido `LAT` cada segundo. |
| `TASK_SUPERVISOR` | 0 | 2 | Vigila latidos, ejecuta el KAT del votador, reinicia tareas. Suscrito al TWDT. |
| `TASK_COMANDOS` | 0 | 1 | Lee órdenes `!inject ...` por UART0 para inyectar fallos. |

---

## 🧠 Máquina de estados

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
| 🟦 `INIT` | NVS, causa del reset, POST, recuperación del checkpoint y arranque de tareas. | arranque |
| 🟩 `NORMAL_MODE` | Los tres sensores coinciden y todas las tareas laten. LED apagado. | main, comprobador, supervisor |
| 🟨 `DEGRADED_MODE` | Un sensor falla; el votador lo enmascara y se avisa de cuál sustituir. | comprobador |
| 🟪 `RECOVERY_MODE` | Se ha reanudado desde un checkpoint o se está reiniciando una tarea. El comprobador no puede sacar al sistema de este estado: solo el supervisor, cuando todas las tareas han latido y el KAT pasa. | main, supervisor |
| 🟥 `ERROR` | Dos o más sensores fallan o una tarea no se recupera. Se detienen las tareas de la P1 y el supervisor; telemetría y órdenes siguen activas. | comprobador, supervisor |

Cada transición queda registrada con su motivo y marca de tiempo, y se envía por telemetría:

```text
W (5435) STF_P2:main: [EST] NORMAL_MODE -> RECOVERY_MODE (tarea sin latido) t=4670574 us
$TLM,15,EST,NORMAL_MODE,RECOVERY_MODE,KAT del votador fallido*E3F6
```

---

## 🔎 Parte 1 · Detección de fallos de software

### Apartado I · Causa del último reset
Al arrancar se lee `esp_reset_reason()`, se guarda en NVS junto con el número de arranques y se imprime:

```text
I (1213) STF_P2:supervision: [RST] causa=POWERON arranques=1
I (1817) STF_P2:supervision: [RST] causa=TASK_WDT arranques=2
```

### Apartado II · Watchdogs
- **Latidos + supervisor** (watchdog propio). Cada tarea vigilada llama a `latido(id)` en cada vuelta de su bucle. Si una tarea no late en `HB_TIMEOUT_MS` = 3 s (3 periodos), el supervisor la da por colgada (`[SUP] votador:SIN LATIDO`), pasa a `RECOVERY_MODE` y la reinicia.
- **Watchdog de tareas del sistema (TWDT)**. El supervisor está suscrito al TWDT (`esp_task_wdt_add`) con `CONFIG_ESP_TASK_WDT_PANIC=y` y 5 s de plazo. Si el propio supervisor se cuelga, el TWDT reinicia el chip y el siguiente arranque informa `causa=TASK_WDT`. *Quién vigila al vigilante.*

### Apartado III · Telemetría con secuencia y CRC16
Por el mismo cable USB (UART0) que el Monitor:

```text
$TLM,<secuencia>,<tipo>,<datos>*<CRC16>
$TLM,4,MED,2048,25.01,1,NORMAL_MODE*CEAC
```

| Campo | Para qué sirve |
|:--|:--|
| `$` | Inicio de trama: el receptor se resincroniza tras un error. |
| secuencia | Sube de uno en uno: un salto indica una trama perdida. |
| tipo | `MED` medida · `EST` cambio de estado · `EVT` evento · `LAT` latido (1 por segundo). |
| CRC16 | CRC16-CCITT (0x1021, inicio 0xFFFF) de todo lo que hay entre `$` y `*`. Si no coincide, la trama llegó corrupta. |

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

## 💾 Parte 2 · Redundancia y checkpointing

### Apartado IV · Dúplex temporal
El monitor calcula cada temperatura **dos veces** y compara los bits. Si no coinciden (fallo transitorio), hace un **tercer cálculo** que desempata 2 de 3:

```text
W (3138) STF_P2:task_monitor: [DUP] discrepancia 25.01 != 17.01, tercer calculo 25.01 -> T = 25.01
```

### Apartado V · Checkpoint en NVS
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

### Apartado VI · Reanudación tras un reset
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
Cada 5 s el supervisor repite el test del votador. Detecta un votador **vivo que calcula mal**, algo que los latidos no ven. Lo repara reiniciando la tarea.

---

## 🗳️ Parte 3 · Recuperación robusta

### Apartado VII · Triple copia votada
El checkpoint se escribe en tres claves de NVS (`ck0`, `ck1`, `ck2`). Al recuperar:

1. Se comprueba el CRC de cada copia → `copias validas=X/3`.
2. Se **votan bit a bit** las tres copias, byte a byte: `(a & b) | (a & c) | (b & c)`.
3. Si el voto tiene CRC válido, se usa. Si no, se usa la copia válida con mayor `seq`.
4. **Scrubbing**: las copias que no coinciden con lo recuperado se reescriben.

| Daño en las copias | CRC válidos | Voto | Resultado |
|:--|:--:|:--:|:--|
| ninguno | 3/3 | OK | reanuda |
| 1 copia | 2/3 | OK | reanuda y repara |
| 2 copias, bits distintos | 1/3 | OK | reanuda y repara |
| **3 copias, bits distintos** | **0/3** | **OK** | **reanuda**: el voto reconstruye un original que ninguna copia conserva |
| 2 copias, **mismo bit** | 1/3 | FALLO | el CRC del voto lo detecta → se usa la copia buena |
| corte tras escribir solo la copia 0 | 3/3 | OK | las dos copias anteriores ganan → reanuda desde el checkpoint previo |

### Apartado VIII · Inyección de fallos y pruebas
Ver la [tabla de órdenes](#-inyección-de-fallos-por-el-puerto-serie) y los [resultados de los tests](#-tests-automáticos-en-el-emulador).

### Apartado IX · Análisis (datos medidos en el emulador)

| Medida | Valor |
|:--|:--:|
| Latencia de detección de una tarea colgada (latidos) | ≈ 3,0–3,5 s (`HB_TIMEOUT_MS` = 3 s + periodo del supervisor) |
| Tiempo de recuperación tras reiniciar la tarea | ≈ 0,5–1,1 s |
| Latencia de detección de un votador que calcula mal (KAT) | ≤ `KAT_PERIODO_MS` = 5 s (5,45 s medido) |
| Muestras perdidas tras un reset | ≤ `CKPT_CADA_N` − 1 = 9 (1 en la prueba) |

<sub>Los tiempos salen de las marcas del log del firmware en QEMU (`tests/_qemu/metricas.json`). En la placa real pueden variar.</sub>

---

## ⌨️ Inyección de fallos por el puerto serie

Se escriben en el Monitor (o los envían los tests). Ningún fallo está activo por defecto.

| Orden | Efecto | Reacción esperada |
|:--|:--|:--|
| `!inject s1` / `s2` / `s3` | Alterna la lectura de ese sensor a 0 | `DEGRADED_MODE` y «sustituir el sensor X» |
| `!inject votador_cuelga` | El votador deja de latir | `SIN LATIDO` → `RECOVERY_MODE` → reinicio → `VIVO` → `NORMAL_MODE` |
| `!inject votador_cuelga_siempre` | Igual, pero no se arregla al reiniciar | 3 reinicios → `IRRECUPERABLE` → `ERROR` |
| `!inject votador_error` | El votador calcula mal | `[KAT] votador:FALLO` → reinicio → `[KAT] votador:OK` |
| `!inject bitflip` | Bit invertido en el dúplex temporal | `[DUP] discrepancia`, enmascarada |
| `!inject tlm_corrupta` | Se altera la siguiente trama tras calcular su CRC | el receptor detecta el CRC erróneo |
| `!inject ckpt_corrupto <n>` | Daña la copia `n` (0..2) del checkpoint | al reiniciar, el voto la corrige |
| `!inject ckpt_corrupto_mismo` | Daña las copias 1 y 2 en el mismo bit | voto `FALLO`, se usa la copia 0 |
| `!inject ckpt_corte` | Corte de alimentación en mitad de un guardado | reanuda desde el checkpoint anterior |
| `!inject wdt` | Bucle infinito en el supervisor | TWDT → reinicio → `causa=TASK_WDT` |
| `!inject reset` | Reinicio software | `causa=SW`, reanuda desde el checkpoint |
| `!ckpt` · `!borrar_ckpt` | Guarda ahora · borra el checkpoint | — |
| `!clear` · `!status` | Quita todos los fallos · muestra estado, fallos y muestras | — |

---

## 🧪 Tests automáticos en el emulador

Los tests de [`tests/`](tests) usan **pytest**. Cada test arranca el firmware en **QEMU** con una flash limpia, se conecta a su puerto serie por TCP, envía órdenes y espera las líneas del log (`dut.expect(...)`), como haría con la placa por USB.

QEMU no emula el ADC del ESP32, así que el entorno `qemu` compila el **mismo firmware** con `-DSTF_SIM_SENSORES`. Los tres sensores leen unos 25 ºC (2072 ± 8 LSB) y todo lo demás es idéntico a la placa real.

| Parte | Test | Comprueba |
|:--:|:--|:--|
| 1 | `test_post_y_arranque_en_frio` | `causa=POWERON`, POST completo, `INIT → NORMAL_MODE`, medida plausible |
| 1 | `test_causa_de_reset_software` | `causa=SW` y contador de arranques |
| 1 | `test_telemetria_secuencia_y_crc` | todas las tramas con CRC correcto y secuencia sin huecos |
| 1 | `test_telemetria_detecta_trama_corrupta` | una trama alterada se detecta por CRC |
| 1 | `test_latido_votador_colgado` | detección por latidos, reinicio y vuelta a `NORMAL_MODE` (mide latencias) |
| 1 | `test_watchdog_de_tareas` | el TWDT reinicia el chip y se registra `causa=TASK_WDT` |
| 2 | `test_duplex_temporal_enmascara_bitflip` | el tercer cálculo enmascara el bit invertido |
| 2 | `test_checkpoint_y_reanudacion_tras_reset` | reanuda desde el checkpoint, el contador continúa, pierde < 10 muestras |
| 2 | `test_kat_detecta_votador_que_calcula_mal` | KAT fallido → reinicio → KAT OK |
| 2 | `test_sensor_defectuoso_degradado_y_vuelta` | `DEGRADED_MODE` con aviso y vuelta a `NORMAL_MODE` |
| 3 | `test_una_copia_corrupta` | 2/3 válidas, voto OK, copias reparadas |
| 3 | `test_dos_copias_corruptas_en_bits_distintos` | 1/3 válidas, voto OK |
| 3 | `test_tres_copias_corruptas_en_bits_distintos` | 0/3 válidas, voto OK |
| 3 | `test_dos_copias_corruptas_en_el_mismo_bit` | voto FALLO detectado por CRC, se usa la copia buena |
| 3 | `test_corte_durante_el_guardado` | reanuda desde el checkpoint anterior |
| 3 | `test_dos_sensores_llevan_a_error` | dos sensores a 0 → `ERROR` |
| 3 | `test_votador_irrecuperable_lleva_a_error` | 3 reinicios fallidos → `ERROR` |

**Resultado: 17/17 tests superados** en QEMU (`esp_develop_9.2.2_20261109`), unos 3,5 minutos en total.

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
3. Compilar para el emulador y lanzar los tests:
   ```bash
   pio run -e qemu
   pytest -v tests
   ```

> ⚠️ **Windows**: ESP-IDF falla con rutas largas. Clona el repositorio en una ruta corta (por ejemplo `C:\stf\Practica2-STF`).

### Ejecutar el firmware a mano en QEMU

```bash
pio run -e qemu
python -m esptool --chip esp32 merge-bin -o flash.bin --pad-to-size 4MB \
    0x1000 .pio/build/qemu/bootloader.bin 0x8000 .pio/build/qemu/partitions.bin 0x10000 .pio/build/qemu/firmware.bin
qemu-system-xtensa -nographic -machine esp32 -drive file=flash.bin,if=mtd,format=raw
```

Se pueden escribir las órdenes `!inject ...` directamente en esa consola. Para salir: `Ctrl+A` y después `X`.

### Wokwi (opcional, no verificado)

Se incluyen [`diagram.json`](diagram.json) y [`wokwi.toml`](wokwi.toml) para simular el firmware **de la placa real** (`pio run -e esp32dev`, con ADC) en Wokwi, con tres módulos NTC alimentados desde GPIO25/15/26. **No se han probado**: Wokwi necesita cuenta y token. Además, el módulo NTC de Wokwi podría tener el termistor en el lado contrario del divisor al montaje de la P1, y en ese caso las temperaturas lejos de 25 ºC saldrían invertidas.

---

## 🗳️ Base de la P1: TMR con tres termistores

Lo que la P2 reutiliza sin cambios funcionales:

- **Votador**, mayoría bit a bit con máscara: `V = ((a & b) | (a & c) | (b & c)) & 0x0FC0`. Se votan los 6 bits más significativos de los 12 del ADC.
- **Comprobador**. Primero el rango válido (`[200, 3900]` LSB) y después las discrepancias por parejas: `dXY = ((x ^ y) & mask) != 0`.

| Fuera de rango | d12 | d13 | d23 | Diagnóstico | Estado |
|:--:|:--:|:--:|:--:|:--|:--:|
| ninguno | ✅ | ✅ | ✅ | Todo correcto | 🟩 `NORMAL_MODE` |
| ninguno | ❌ | ❌ | ✅ | Falla el **sensor 1** | 🟨 `DEGRADED_MODE` |
| ninguno | ❌ | ✅ | ❌ | Falla el **sensor 2** | 🟨 `DEGRADED_MODE` |
| ninguno | ✅ | ❌ | ❌ | Falla el **sensor 3** | 🟨 `DEGRADED_MODE` |
| ninguno | ❌ | ❌ | ❌ | Discrepan los tres | 🟥 `ERROR` |
| 1 sensor | — | — | — | Ese sensor, si los otros dos coinciden | 🟨 `DEGRADED_MODE` |
| ≥ 2 sensores | — | — | — | Fallo crítico | 🟥 `ERROR` |

<sub>✅ = coinciden · ❌ = discrepan</sub>

- **Alimentación por GPIO**: cada termistor solo está encendido durante la lectura (10 ms).

---

## 🔌 Hardware

Mismo montaje que la P1. No hace falta nada nuevo: la telemetría y las órdenes van por el cable USB.

```
   GPIO de alimentación
          │
       [ NTC ]   ← termistor 10 kΩ (β = 3950)
          │
          ├──────────► ADC IN
          │
       [ 10K ]   ← resistencia fija (una por termistor, no compartida)
          │
         GND
```

| Termistor | Entrada ADC | Canal | GPIO alimentación |
|:--:|:--:|:--:|:--:|
| **T1** | `GPIO34` | `ADC1_CH6` | `GPIO25` |
| **T2** | `GPIO35` | `ADC1_CH7` | `GPIO15` |
| **T3** | `GPIO32` | `ADC1_CH4` | `GPIO26` |
| LED de estado | — | — | `GPIO2` (encendido fuera de `NORMAL_MODE`) |

---

## ⚙️ Configuración

En [`include/config.h`](include/config.h) y [`sdkconfig.defaults`](sdkconfig.defaults):

| Parámetro | Valor | Descripción |
|:--|:--:|:--|
| `VOTADOR_MASK` | `0x0FC0` | Bits que participan en la votación y la comparación |
| `SENSOR_LSB_MIN` / `MAX` | `200` / `3900` | Rango válido de lectura del ADC |
| Frecuencia · `N` | `1 Hz` · `5` | Muestreo y periodos entre diagnósticos |
| `HB_TIMEOUT_MS` | `3000` | Tiempo sin latido para dar una tarea por colgada (3T) |
| `SUP_PERIODO_MS` | `500` | Periodo de revisión del supervisor |
| `SUP_MAX_REINICIOS` | `3` | Reinicios de una tarea antes de pasar a `ERROR` |
| `KAT_PERIODO_MS` | `5000` | Periodo del test de respuesta conocida del votador |
| `CKPT_CADA_N` | `10` | Muestras entre checkpoints |
| `CONFIG_ESP_TASK_WDT_TIMEOUT_S` | `5` | Plazo del watchdog de tareas (con panic y reinicio) |

---

## 🚀 Compilar y ejecutar

| Entorno | Para qué | Sensores |
|:--|:--|:--|
| `esp32dev` | Placa real (o Wokwi) | ADC real |
| `qemu` | Emulador QEMU y tests | simulados (`STF_SIM_SENSORES`) |

```bash
pio run -e esp32dev               # compilar para la placa
pio run -e esp32dev -t upload     # flashear
pio device monitor                # monitor serie (115200 baudios)

pio run -e qemu && pytest -v tests   # compilar para el emulador y probar
```

---

## 📁 Estructura del proyecto

```
Practica2-STF/
├── platformio.ini            # Entornos esp32dev (placa) y qemu (emulador)
├── sdkconfig.defaults        # TWDT con panic y reinicio
├── diagram.json, wokwi.toml  # Simulación en Wokwi (opcional, no verificada)
├── include/
│   ├── config.h              # Pines, estados, umbrales y parámetros de tareas
│   ├── system.h              # Framework de máquina de estados y tareas (P1)
│   ├── therm.h               # Driver del termistor (P1)
│   ├── tmr.h                 # Votación, diagnóstico y CRC16 como funciones puras
│   ├── supervision.h         # Latidos, estados con motivo, causa de reset, POST/KAT
│   ├── checkpoint.h          # Checkpoint con triple copia votada
│   ├── telemetria.h          # Tramas $TLM con secuencia y CRC16
│   └── fallos.h              # Banderas de inyección de fallos
├── src/
│   ├── main.c                # Máquina de estados INIT/NORMAL/DEGRADED/RECOVERY/ERROR
│   ├── system.c, therm.c     # P1 (therm.c con sensores simulados para QEMU)
│   ├── task_sensor.c         # 🌡️ Muestreo (P1) + latido + fallos de sensor
│   ├── task_votador.c        # 🗳️ Votación (P1) + latido + cuelgue inyectable
│   ├── task_comprobador.c    # 🔍 Diagnóstico (P1) + latido
│   ├── task_monitor.c        # 🖥️ Salida + dúplex temporal + checkpoint
│   ├── task_telemetria.c     # 📡 Telemetría
│   ├── task_supervisor.c     # 🐕 Latidos, KAT, reinicio de tareas, TWDT
│   ├── task_comandos.c       # ⌨️ Órdenes !inject por UART0
│   ├── tmr.c, supervision.c, checkpoint.c, fallos.c
└── tests/
    ├── conftest.py           # Arranca QEMU, DUT con expect()/write(), CRC16
    ├── test_parte1_deteccion.py
    ├── test_parte2_checkpoint.py
    ├── test_parte3_recuperacion.py
    └── requirements.txt
```

---

## 👥 Créditos

- **Framework base** (`system.c/h`, plantillas de tareas): Dr. Fernando León, Universidad de Córdoba.
- **Desarrollo de la práctica**: equipo de STF.

<div align="center">

---

Distribuido bajo licencia **GNU GPL v3** o posterior.

<sub>Hecho con ☕, tres termistores que no siempre se ponen de acuerdo y tres copias de un checkpoint que sí.</sub>

</div>
