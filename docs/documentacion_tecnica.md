# Documentación técnica

Descripción del firmware: tareas y módulos, interfaces de programación (API), máquina de estados, protocolos de comunicación y modelos de datos. Para la motivación y un resumen del proyecto, ver el [README](../README.md).

## Índice

1. [Arquitectura](#1-arquitectura)
2. [Máquina de estados](#2-máquina-de-estados)
3. [Módulos y API](#3-módulos-y-api)
4. [Protocolo de telemetría](#4-protocolo-de-telemetría)
5. [Protocolo de órdenes e inyección de fallos](#5-protocolo-de-órdenes-e-inyección-de-fallos)
6. [Modelos de datos](#6-modelos-de-datos)
7. [Mecanismos de tolerancia a fallos](#7-mecanismos-de-tolerancia-a-fallos)
8. [Parámetros de configuración](#8-parámetros-de-configuración)
9. [Verificación](#9-verificación)

---

## 1. Arquitectura

El firmware se ejecuta sobre FreeRTOS (ESP-IDF 5.4) y se organiza en siete tareas: las cuatro de la Práctica 1, que forman la cadena de medida con TMR, y tres nuevas que vigilan, informan y permiten provocar averías. Las tareas se comunican por buffers cíclicos (`RingbufHandle_t`); ninguna comparte variables con otra salvo los latidos y los contadores del checkpoint, que son `volatile` y de escritura única.

```mermaid
flowchart LR
    subgraph P1["Cadena de medida (P1)"]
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

| Tarea | Núcleo | Prioridad | Vigilada por | Función |
|:--|:--:|:--:|:--|:--|
| `TASK_SENSOR` | 0 | 0 | supervisor | Lee los tres termistores a 1 Hz y reparte las lecturas al votador y, cada N = 5 periodos, al comprobador. Aplica los fallos de sensor inyectados. |
| `TASK_VOTADOR` | 1 | 0 | supervisor y KAT | Mayoría bit a bit con máscara. Puede colgarse o calcular mal por inyección. |
| `TASK_COMPROBADOR` | 1 | 0 | supervisor | Rango válido y discrepancias por parejas; decide `NORMAL`, `DEGRADED` o `ERROR`. |
| `TASK_MONITOR` | 1 | 0 | supervisor | Convierte a temperatura con dúplex temporal, muestra la medida y guarda el checkpoint. |
| `TASK_TELEMETRIA` | 1 | 0 | supervisor | Empaqueta eventos y medidas en tramas con secuencia y CRC16; emite un latido `LAT` por segundo. |
| `TASK_SUPERVISOR` | 0 | 2 | TWDT del chip | Revisa los latidos cada 500 ms, ejecuta el KAT del votador cada 5 s y reinicia tareas. |
| `TASK_COMANDOS` | 0 | 1 | — | Lee órdenes por UART0 y activa los fallos. |

La tarea principal (`app_main`, en [`src/main.c`](../src/main.c)) ejecuta la máquina de estados con las macros del framework de la asignatura (`STATE_MACHINE`, `STATE`, ...).

## 2. Máquina de estados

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

| Estado | Valor | Qué ocurre | Quién lo solicita |
|:--|:--:|:--|:--|
| `INIT` | 0 | Inicializa NVS, registra la causa del reinicio, ejecuta el POST, recupera el checkpoint y arranca las tareas. | arranque |
| `NORMAL_MODE` | 1 | Los tres sensores coinciden y todas las tareas laten. LED apagado. | main, comprobador, supervisor |
| `DEGRADED_MODE` | 2 | Un sensor falla; el votador lo enmascara y se avisa de cuál sustituir. | comprobador |
| `RECOVERY_MODE` | 3 | Se ha reanudado desde un checkpoint o se está reiniciando una tarea. Solo el supervisor lo abandona, cuando todas las tareas han latido y el KAT pasa. | main, supervisor |
| `ERROR` | 4 | Dos o más sensores fallan, el POST falla o una tarea no se recupera. Se detienen la cadena de medida y el supervisor; telemetría y órdenes siguen activas. | main, comprobador, supervisor |

Los cambios se piden con `estado_solicitar(nuevo, motivo)`, que guarda el motivo y lo envía a la máquina de estados como evento. Cada transición se registra en el log y por telemetría:

```text
W (5435) STF_P2:main: [EST] NORMAL_MODE -> RECOVERY_MODE (tarea sin latido) t=4670574 us
$TLM,15,EST,NORMAL_MODE,RECOVERY_MODE,KAT del votador fallido*E3F6
```

## 3. Módulos y API

### `system.h` / `system.c` — framework de la asignatura

Proporcionado por el profesor (Dr. Fernando León); no se ha modificado.

| Elemento | Descripción |
|:--|:--|
| `system_create(sys, id)` | Crea el sistema: mutex de estado, semáforo de cambio de estado y bucle de eventos. |
| `system_register_state`, `system_set_default_state` | Declaran los estados posibles y el inicial. |
| `system_task_start_in_core(sys, task, fn, nombre, pila, args, prio, núcleo)` | Arranca una tarea FreeRTOS asociada al sistema. |
| `system_task_stop(sys, task, timeout_ms)` | Pide a una tarea que termine y espera a que lo confirme. |
| `STATE_MACHINE`, `STATE(x)`, `STATE_END()` | Macros para escribir la máquina de estados. |
| `TASK_BEGIN`, `TASK_LOOP`, `TASK_END`, `TASK_ARGS` | Macros para el cuerpo de una tarea que se puede detener desde fuera. |
| `SWITCH_ST(sys, st)` | Envía un evento de cambio de estado. |

### `therm.h` / `therm.c` — termistor (P1)

| Función | Descripción |
|:--|:--|
| `therm_config(t, adc, canal, pin)` | Asocia un termistor a un canal del ADC y a su GPIO de alimentación. |
| `therm_read_lsb(t)` | Enciende el termistor, espera 10 ms, lee el ADC (0–4095) y lo apaga. |
| `therm_read_v(t)`, `therm_read_t(t)` | Lectura en voltios o en grados Celsius. |
| `_therm_lsb2v(lsb)`, `_therm_v2t(v)` | Conversiones: LSB → V y V → ºC con la ecuación β (β = 3950, R₀ = 10 kΩ a 25 ºC). |

Con `-DSTF_SIM_SENSORES` (entorno `qemu`), `therm_read_lsb` devuelve un valor simulado de 2072 ± 8 LSB (unos 25 ºC), porque QEMU no emula el ADC.

### `tmr.h` / `tmr.c` — votación, diagnóstico y CRC

Funciones puras (sin efectos secundarios), lo que permite probarlas con entradas conocidas en el POST y el KAT.

| Función | Descripción |
|:--|:--|
| `uint16_t tmr_votar(a, b, c, mask)` | `((a & b) \| (a & c) \| (b & c)) & mask`. |
| `tmr_diag_t tmr_diagnosticar(a, b, c, mask)` | Devuelve el sensor defectuoso (`SENSOR_NINGUNO`, 1–3 o `SENSOR_CRITICO`) y el estado que corresponde. |
| `uint16_t crc16_ccitt(datos, len)` | CRC16-CCITT: polinomio `0x1021`, valor inicial `0xFFFF`. |

### `supervision.h` / `supervision.c` — latidos, estados, reinicios, POST y KAT

| Elemento | Descripción |
|:--|:--|
| `void latido(tarea_id_t id)` | Cada tarea vigilada la llama en cada vuelta: guarda la hora actual en `latido_ultimo_us[id]`. |
| `void estado_solicitar(nuevo, motivo)` | Pide un cambio de estado indicando el motivo. |
| `const char *estado_nombre(e)`, `estado_motivo()` | Textos para el log y la telemetría. |
| `void reset_registrar(void)` | Lee `esp_reset_reason()`, incrementa el contador de arranques en NVS y lo imprime. |
| `bool post_ejecutar(mask)` | Test de arranque: votador, comprobador, CRC16, NVS y voto del checkpoint. |
| `bool kat_votador(mask)` | Test de respuesta conocida del votador (también se usa en marcha). |

### `checkpoint.h` / `checkpoint.c` — checkpoint con triple copia

| Función | Descripción |
|:--|:--|
| `checkpoint_init()` | Abre el espacio `stf_ckpt` de NVS. |
| `checkpoint_guardar(estado, interrumpir)` | Escribe las tres copias. Con `interrumpir = true` simula un corte de alimentación tras la primera. |
| `ckpt_recuperacion_t checkpoint_recuperar()` | Lee las copias, comprueba su CRC, las vota y repara las dañadas. |
| `checkpoint_votar_bytes(a, b, c, salida, len)` | Voto mayoritario bit a bit de tres bloques de memoria. |
| `checkpoint_crc(c)` | CRC16 de todos los campos menos el propio `crc`. |
| `checkpoint_corromper(copia, mismo_bit)`, `checkpoint_borrar()` | Para la inyección de fallos y para empezar de cero. |

### `telemetria.h` / `task_telemetria.c`

| Función | Descripción |
|:--|:--|
| `telemetria_init()` | Crea el buzón de mensajes de telemetría. |
| `telemetria_enviar(tipo, fmt, ...)` | Cualquier tarea deja un mensaje (formato tipo `printf`); la tarea de telemetría le pone número de secuencia y CRC y lo emite. No bloquea: si el buzón está lleno, se descarta y se avisa. |

### `fallos.h` / `fallos.c` — interruptores de averías

| Función | Descripción |
|:--|:--|
| `fallo_activar(f)`, `fallo_limpiar(f)`, `fallo_conmutar(f)` | Encienden, apagan o invierten fallos de la máscara. |
| `bool fallo_activo(f)` | Consulta un fallo permanente. |
| `bool fallo_consumir(f)` | Consulta y apaga un fallo de un solo uso (por ejemplo, un bit invertido). |
| `uint32_t fallos_actuales()` | Máscara completa, para `!status`. |

Todas las operaciones son atómicas, porque las llaman tareas distintas.

## 4. Protocolo de telemetría

Las tramas salen por UART0 (115200 baudios, el mismo cable USB que el Monitor), intercaladas con el log, en una línea cada una:

```text
$TLM,<secuencia>,<tipo>,<datos>*<CRC16>
```

| Campo | Formato | Uso |
|:--|:--|:--|
| `$` | carácter | Inicio de trama: permite resincronizarse tras un error. |
| secuencia | entero decimal, empieza en 0 tras cada arranque | Sube de uno en uno: un salto indica una trama perdida. |
| tipo | `MED`, `EST`, `EVT` o `LAT` | Tipo de contenido. |
| datos | campos separados por comas | Dependen del tipo (tabla siguiente). |
| CRC16 | 4 cifras hexadecimales en mayúsculas | CRC16-CCITT de todo lo que hay entre `$` y `*` (sin incluirlos). |

| Tipo | Datos | Ejemplo |
|:--|:--|:--|
| `MED` | `lsb,temperatura,n_muestra,estado` | `$TLM,4,MED,2048,25.01,1,NORMAL_MODE*CEAC` |
| `EST` | `estado_anterior,estado_nuevo,motivo` | `$TLM,15,EST,NORMAL_MODE,RECOVERY_MODE,KAT del votador fallido*E3F6` |
| `LAT` | `ms_desde_arranque,muestras,estado` (una por segundo) | `$TLM,3,LAT,1766,0,NORMAL_MODE*C98D` |
| `EVT` | `nombre,parámetros...` | `$TLM,0,EVT,RESET,POWERON,1*9331` |

Eventos (`EVT`) definidos:

| Evento | Parámetros | Origen |
|:--|:--|:--|
| `RESET` | causa, número de arranque | arranque |
| `POST` | `OK` / `FALLO` | arranque |
| `CKP_GUARDADO` | n.º de muestra, n.º de checkpoint | monitor |
| `CKP_REANUDA` | n.º de muestra, n.º de checkpoint, copias válidas | arranque |
| `CKP_IRRECUPERABLE` | — | arranque |
| `DIAG` | sensor defectuoso, lecturas de los 3 sensores | comprobador |
| `DUPLEX` | primer cálculo, segundo cálculo, valor final | monitor |
| `SIN_LATIDO`, `VIVO`, `IRRECUPERABLE` | nombre de la tarea | supervisor |
| `KAT_FALLO`, `KAT_OK` | `votador` | supervisor |
| `INJECT` | orden recibida | comandos |

El receptor valida cada trama recalculando el CRC (en [`tests/conftest.py`](../tests/conftest.py) hay una implementación de referencia en Python, `crc16_ccitt` y `tramas`).

## 5. Protocolo de órdenes e inyección de fallos

Las órdenes se envían por el mismo puerto serie, una por línea (terminada en `\n` o `\r\n`). Cada orden recibida se confirma en el log con `[CMD]`. Ningún fallo está activo al arrancar.

| Orden | Bit de fallo | Efecto | Reacción esperada |
|:--|:--|:--|:--|
| `!inject s1` / `s2` / `s3` | `F_SENSOR1..3` | Activa o desactiva una lectura a 0 en ese sensor | `DEGRADED_MODE` y «sustituir el sensor X» |
| `!inject votador_cuelga` | `F_VOTADOR_CUELGA` | El votador deja de latir una vez | `SIN LATIDO` → `RECOVERY_MODE` → reinicio → `VIVO` → `NORMAL_MODE` |
| `!inject votador_cuelga_siempre` | `F_VOTADOR_CUELGA_SIEMPRE` | Igual, pero persiste tras reiniciar | 3 reinicios → `IRRECUPERABLE` → `ERROR` |
| `!inject votador_error` | `F_VOTADOR_ERROR` | El votador calcula mal | `[KAT] votador:FALLO` → reinicio → `[KAT] votador:OK` |
| `!inject bitflip` | `F_BITFLIP` | Un bit invertido en uno de los cálculos del dúplex | `[DUP] discrepancia`, enmascarada |
| `!inject tlm_corrupta` | `F_TLM_CORRUPTA` | Altera la siguiente trama después de calcular su CRC | el receptor detecta el CRC erróneo |
| `!inject ckpt_corrupto <n>` | — | Daña un bit de la copia `n` (0 a 2) del checkpoint | al reiniciar, el voto la corrige |
| `!inject ckpt_corrupto_mismo` | — | Daña las copias 1 y 2 en el mismo bit | voto `FALLO`, se usa la copia 0 |
| `!inject ckpt_corte` | — | Corte simulado tras escribir solo la primera copia | reanuda desde el checkpoint anterior |
| `!inject wdt` | `F_SUP_CUELGA` | Bucle infinito en el supervisor | TWDT → reinicio → `causa=TASK_WDT` |
| `!inject reset` | — | Reinicio por software (`esp_restart`) | `causa=SW`, reanuda desde el checkpoint |
| `!ckpt` | — | Guarda un checkpoint ahora | — |
| `!borrar_ckpt` | — | Borra el checkpoint | el siguiente arranque es en frío |
| `!clear` | todos | Quita todos los fallos | — |
| `!status` | — | Muestra estado, máscara de fallos y muestras | `[CMD] estado=... fallos=0x.... muestras=...` |

## 6. Modelos de datos

### Mensajes entre tareas ([`include/config.h`](../include/config.h))

| Tipo | Campos | De → a |
|:--|:--|:--|
| `sensor_to_votador_msg_t` | `temp1`, `temp2`, `temp3` (`uint16_t`, LSB del ADC) | sensor → votador |
| `sensor_to_comprobador_msg_t` | igual | sensor → comprobador |
| `monitor_msg_t` | `source` (`MSG_FROM_SENSOR` / `COMPROBADOR` / `VOTADOR`) y una unión con las tres temperaturas (`float`), el sensor defectuoso (`uint8_t`) o el LSB votado (`uint16_t`) | sensor, comprobador, votador → monitor |
| `tlm_msg_t` | `tipo` (`tlm_tipo_t`) y `datos` (texto, 96 caracteres como máximo) | cualquiera → telemetría |

### Checkpoint (`ckpt_t`, 16 bytes, empaquetado)

| Campo | Tipo | Bytes | Descripción |
|:--|:--|:--:|:--|
| `version` | `uint16_t` | 2 | `CKPT_VERSION` (= 2); descarta formatos antiguos |
| `seq` | `uint32_t` | 4 | número de checkpoint, creciente |
| `n_muestras` | `uint32_t` | 4 | muestras procesadas |
| `ultimo_lsb` | `uint16_t` | 2 | último valor votado |
| `estado` | `uint8_t` | 1 | estado de la máquina al guardar |
| `sensor_defectuoso` | `uint8_t` | 1 | último diagnóstico |
| `crc` | `uint16_t` | 2 | CRC16 de los 14 bytes anteriores |

El resultado de la recuperación se devuelve en `ckpt_recuperacion_t`: `recuperado`, `copias_validas` (0–3), `voto_ok` y el `ckpt` elegido.

### Memoria no volátil (NVS)

| Espacio | Clave | Tipo | Contenido |
|:--|:--|:--|:--|
| `stf_ckpt` | `ck0`, `ck1`, `ck2` | blob de 16 bytes | las tres copias del checkpoint |
| `stf_rst` | `arranques` | `uint32_t` | número de arranques |
| `stf_rst` | `ultima` | `uint8_t` | causa del último reinicio (`esp_reset_reason_t`) |
| `stf_post` | `test` | `uint32_t` | patrón de prueba que escribe y relee el POST |

### Máscara de fallos ([`include/fallos.h`](../include/fallos.h))

| Bit | Constante | Bit | Constante |
|:--:|:--|:--:|:--|
| 0 | `F_SENSOR1` | 5 | `F_VOTADOR_ERROR` |
| 1 | `F_SENSOR2` | 6 | `F_BITFLIP` |
| 2 | `F_SENSOR3` | 7 | `F_TLM_CORRUPTA` |
| 3 | `F_VOTADOR_CUELGA` | 8 | `F_SUP_CUELGA` |
| 4 | `F_VOTADOR_CUELGA_SIEMPRE` | | |

## 7. Mecanismos de tolerancia a fallos

Cada mecanismo se describe según el ciclo detección → contención → recuperación.

| Fallo | Detección | Contención / enmascaramiento | Recuperación |
|:--|:--|:--|:--|
| Sensor que lee mal | Comprobador: rango y discrepancias por parejas | Votador TMR bit a bit | `DEGRADED_MODE` y aviso; vuelve sola a `NORMAL_MODE` si el sensor se recupera |
| Dos o más sensores | Comprobador | — (no hay mayoría) | Parada segura en `ERROR` |
| Tarea colgada | Latidos + supervisor (3 s) | `RECOVERY_MODE` | Reinicio de la tarea (hasta 3 veces) |
| Tarea que calcula mal | KAT periódico (5 s) | `RECOVERY_MODE` | Reinicio de la tarea |
| Supervisor colgado | Watchdog de tareas del chip (TWDT, 5 s) | Reinicio del chip | Reanudación desde el checkpoint |
| Fallo transitorio en el cálculo | Dúplex temporal (doble cálculo) | Tercer cálculo y voto 2 de 3 | Inmediata |
| Reinicio del chip | Causa del reinicio en NVS | — | Checkpoint: se pierden como mucho 9 muestras |
| Checkpoint dañado | CRC de cada copia | Voto bit a bit de las 3 copias | Reescritura de las copias dañadas (*scrubbing*) |
| Corte durante el guardado | CRC y número de secuencia | Las copias anteriores ganan el voto | Reanudación desde el checkpoint previo |
| Trama de telemetría corrupta o perdida | CRC16 y número de secuencia en el receptor | — | El receptor la descarta |
| Módulo defectuoso desde el arranque | POST con respuestas conocidas | No se arranca | `ERROR` |

### Detalles

**Latidos.** Cada tarea vigilada llama a `latido(id)` en cada vuelta de su bucle. El supervisor revisa cada `SUP_PERIODO_MS` = 500 ms; si una tarea lleva más de `HB_TIMEOUT_MS` = 3000 ms sin latir (tres periodos de muestreo), la detiene y la vuelve a arrancar. Tras `SUP_MAX_REINICIOS` = 3 intentos fallidos la declara irrecuperable.

**TWDT.** El supervisor está suscrito al watchdog de tareas del ESP-IDF (`esp_task_wdt_add`) con `CONFIG_ESP_TASK_WDT_PANIC=y` y 5 s de plazo, de modo que también el vigilante está vigilado.

**POST y KAT.** Pruebas con entradas cuya salida se conoce:

```text
votador          votar(0x0A00, 0x0A00, 0x0123) == 0x0A00 · votar(0x0FFF, 0, 0x0FFF) == 0x0FC0
comprobador      (2072,2072,2072) → NORMAL · (2072,2072,0) → sensor 3 · (0,0,2072) → ERROR
crc16            CRC16("123456789") == 0x29B1
nvs              escribir y releer un patrón
voto_checkpoint  tres copias, una dañada → el voto devuelve la buena
```

**Dúplex temporal.** El monitor calcula la temperatura dos veces y compara los bits del resultado. Si difieren, hace un tercer cálculo y se queda con el valor que se repite.

**Checkpoint.** Cada `CKPT_CADA_N` = 10 muestras. Al recuperar:

1. Se comprueba el CRC de cada copia (`copias validas=X/3`).
2. Se votan las tres copias bit a bit: `(a & b) | (a & c) | (b & c)`.
3. Si el resultado tiene un CRC válido, se usa; si no, se usa la copia válida con mayor `seq`.
4. Las copias distintas de lo recuperado se reescriben.

| Daño en las copias | CRC válidos | Voto | Resultado |
|:--|:--:|:--:|:--|
| ninguno | 3/3 | OK | reanuda |
| 1 copia | 2/3 | OK | reanuda y repara |
| 2 copias, bits distintos | 1/3 | OK | reanuda y repara |
| 3 copias, bits distintos | 0/3 | OK | el voto reconstruye un original que ninguna copia conserva |
| 2 copias, mismo bit | 1/3 | FALLO | el CRC del voto lo detecta y se usa la copia buena |
| corte tras escribir solo la copia 0 | 3/3 | OK | reanuda desde el checkpoint anterior |

**Base de la P1.** El comprobador primero mira el rango (`[200, 3900]` LSB) y luego las discrepancias por parejas `dXY = ((x ^ y) & mask) != 0`, con `mask = 0x0FC0` (los 6 bits altos de los 12 del ADC):

| Fuera de rango | d12 | d13 | d23 | Diagnóstico | Estado |
|:--:|:--:|:--:|:--:|:--|:--:|
| ninguno | no | no | no | Todo correcto | `NORMAL_MODE` |
| ninguno | sí | sí | no | Falla el sensor 1 | `DEGRADED_MODE` |
| ninguno | sí | no | sí | Falla el sensor 2 | `DEGRADED_MODE` |
| ninguno | no | sí | sí | Falla el sensor 3 | `DEGRADED_MODE` |
| ninguno | sí | sí | sí | Discrepan los tres | `ERROR` |
| 1 sensor | — | — | — | Ese sensor, si los otros dos coinciden | `DEGRADED_MODE` |
| 2 o más | — | — | — | Fallo crítico | `ERROR` |

## 8. Parámetros de configuración

En [`include/config.h`](../include/config.h) y [`sdkconfig.defaults`](../sdkconfig.defaults):

| Parámetro | Valor | Descripción |
|:--|:--:|:--|
| `VOTADOR_MASK` | `0x0FC0` | Bits que participan en la votación y la comparación |
| `SENSOR_LSB_MIN` / `MAX` | `200` / `3900` | Rango válido de lectura del ADC |
| Frecuencia / `N` | 1 Hz / 5 | Muestreo y periodos entre diagnósticos |
| `HB_TIMEOUT_MS` | 3000 | Tiempo sin latido para dar una tarea por colgada |
| `SUP_PERIODO_MS` | 500 | Periodo de revisión del supervisor |
| `SUP_MAX_REINICIOS` | 3 | Reinicios de una tarea antes de pasar a `ERROR` |
| `KAT_PERIODO_MS` | 5000 | Periodo del test de respuesta conocida del votador |
| `CKPT_CADA_N` | 10 | Muestras entre checkpoints |
| `BUFFER_SIZE` | 2048 | Tamaño de cada buffer cíclico (bytes) |
| `CONFIG_ESP_TASK_WDT_TIMEOUT_S` | 5 | Plazo del watchdog de tareas (con panic y reinicio) |

| Entorno PlatformIO | Para qué | Sensores |
|:--|:--|:--|
| `esp32dev` | Placa real | ADC real |
| `qemu` | Emulador QEMU y tests | simulados (`-DSTF_SIM_SENSORES`) |

## 9. Verificación

17 pruebas automáticas (pytest) arrancan el firmware en QEMU con una memoria limpia, provocan averías por el puerto serie y comprueban la reacción en el log, como se haría con la placa conectada por USB. Resultado: **17 de 17 superadas** (QEMU `esp_develop_9.2.2_20261109`, unos 3,5 minutos).

| Parte | Prueba | Comprueba |
|:--:|:--|:--|
| 1 | `test_post_y_arranque_en_frio` | `causa=POWERON`, POST completo, `INIT → NORMAL_MODE`, medida plausible |
| 1 | `test_causa_de_reset_software` | `causa=SW` y contador de arranques |
| 1 | `test_telemetria_secuencia_y_crc` | todas las tramas con CRC correcto y secuencia sin huecos |
| 1 | `test_telemetria_detecta_trama_corrupta` | una trama alterada se detecta por CRC |
| 1 | `test_latido_votador_colgado` | detección por latidos, reinicio y vuelta a `NORMAL_MODE` (mide latencias) |
| 1 | `test_watchdog_de_tareas` | el TWDT reinicia el chip y se registra `causa=TASK_WDT` |
| 2 | `test_duplex_temporal_enmascara_bitflip` | el tercer cálculo enmascara el bit invertido |
| 2 | `test_checkpoint_y_reanudacion_tras_reset` | reanuda desde el checkpoint y se pierden menos de 10 muestras |
| 2 | `test_kat_detecta_votador_que_calcula_mal` | KAT fallido → reinicio → KAT OK |
| 2 | `test_sensor_defectuoso_degradado_y_vuelta` | `DEGRADED_MODE` con aviso y vuelta a `NORMAL_MODE` |
| 3 | `test_una_copia_corrupta` | 2/3 válidas, voto OK, copias reparadas |
| 3 | `test_dos_copias_corruptas_en_bits_distintos` | 1/3 válidas, voto OK |
| 3 | `test_tres_copias_corruptas_en_bits_distintos` | 0/3 válidas, voto OK |
| 3 | `test_dos_copias_corruptas_en_el_mismo_bit` | voto FALLO detectado por CRC, se usa la copia buena |
| 3 | `test_corte_durante_el_guardado` | reanuda desde el checkpoint anterior |
| 3 | `test_dos_sensores_llevan_a_error` | dos sensores a 0 → `ERROR` |
| 3 | `test_votador_irrecuperable_lleva_a_error` | 3 reinicios fallidos → `ERROR` |

Tiempos medidos (marcas del log del firmware en QEMU; en la placa real pueden variar):

| Medida | Valor |
|:--|:--:|
| Detección de una tarea colgada (latidos) | 3,0–3,5 s (`HB_TIMEOUT_MS` más el periodo del supervisor) |
| Recuperación tras reiniciar la tarea | 0,5–1,1 s |
| Detección de un votador que calcula mal (KAT) | hasta `KAT_PERIODO_MS` = 5 s (5,45 s medido) |
| Muestras perdidas tras un reinicio | como mucho `CKPT_CADA_N` − 1 = 9 (1 en la prueba) |
