<div align="center">

# 🌡️ Sistema Tolerante a Fallos con TMR

### Redundancia Modular Triple con tres termistores sobre ESP32 + FreeRTOS

![ESP32](https://img.shields.io/badge/ESP32-DevKit-E7352C?style=for-the-badge&logo=espressif&logoColor=white)
![ESP-IDF](https://img.shields.io/badge/ESP--IDF-framework-red?style=for-the-badge&logo=espressif&logoColor=white)
![FreeRTOS](https://img.shields.io/badge/FreeRTOS-RTOS-2E7D32?style=for-the-badge)
![PlatformIO](https://img.shields.io/badge/PlatformIO-build-F5822A?style=for-the-badge&logo=platformio&logoColor=white)
![C](https://img.shields.io/badge/C-lenguaje-00599C?style=for-the-badge&logo=c&logoColor=white)
![License](https://img.shields.io/badge/licencia-GPL--3.0-blue?style=for-the-badge)

*Práctica de **Sistemas Tolerantes a Fallos (STF)** · Universidad de Córdoba*

</div>

---

## 📖 Índice

- [¿Qué hace?](#-qué-hace)
- [Arquitectura](#-arquitectura)
- [Máquina de estados](#-máquina-de-estados)
- [El votador: mayoría bit a bit](#-el-votador-mayoría-bit-a-bit)
- [El comprobador: diagnóstico de fallos](#-el-comprobador-diagnóstico-de-fallos)
- [Hardware](#-hardware)
- [Configuración](#%EF%B8%8F-configuración)
- [Compilar y flashear](#-compilar-y-flashear)
- [Estructura del proyecto](#-estructura-del-proyecto)
- [Créditos](#-créditos)

---

## 🎯 ¿Qué hace?

El sistema mide la temperatura con **tres termistores NTC idénticos** y aplica **TMR (Triple Modular Redundancy)**:

- 🗳️ **Enmascara fallos** — un *votador* combina las tres lecturas por mayoría bit a bit, de modo que un sensor averiado no altera el resultado.
- 🔍 **Detecta y localiza fallos** — un *comprobador* compara los sensores por parejas y comprueba que cada lectura esté en rango, identificando **qué sensor** falla.
- 🔁 **Se degrada con elegancia** — el sistema pasa de `NORMAL_MODE` a `DEGRADED_MODE` (sigue midiendo y avisa de qué sensor sustituir) o a `ERROR` (parada controlada) según la gravedad.
- 🔋 **Ahorra energía** — cada termistor se alimenta desde un GPIO que solo se activa durante la lectura.

---

## 🏗️ Arquitectura

Cuatro tareas FreeRTOS repartidas entre los dos núcleos del ESP32, comunicadas mediante *ring buffers*:

```mermaid
flowchart LR
    subgraph CORE0["⚙️ CORE 0"]
        S["🌡️ SENSOR<br/><small>lee T1, T2, T3 a 1 Hz</small>"]
    end

    subgraph CORE1["⚙️ CORE 1"]
        V["🗳️ VOTADOR<br/><small>mayoría bit a bit + máscara</small>"]
        C["🔍 COMPROBADOR<br/><small>diagnóstico cada N periodos</small>"]
        M["🖥️ MONITOR<br/><small>muestra T y avisos</small>"]
    end

    SM(("🧠 Máquina<br/>de estados<br/><small>app_main</small>"))

    S -- "rbuf_votador<br/>(cada periodo)" --> V
    S -- "rbuf_comprobador<br/>(cada N = 5 periodos)" --> C
    V -- "LSB votado" --> M
    C -- "sensor defectuoso" --> M
    C -. "SWITCH_ST" .-> SM
    SM -. "estado actual" .-> M
```

| Tarea | Núcleo | Función |
|:--|:--:|:--|
| **`TASK_SENSOR`** | 0 | Temporizador periódico (`esp_timer`). Enciende los 3 termistores, espera 10 ms, lee el ADC en crudo (12 bits) y los apaga. Envía las lecturas al votador **cada periodo** y al comprobador **cada N periodos**. Incluye un *watchdog* software que reinicia el ESP32 si el muestreo se bloquea. |
| **`TASK_VOTADOR`** | 1 | Calcula la mayoría bit a bit de las tres lecturas aplicando la máscara y envía el valor resultante al monitor. |
| **`TASK_COMPROBADOR`** | 1 | Compara los sensores por parejas, comprueba rangos, determina el sensor defectuoso y solicita el cambio de estado del sistema. |
| **`TASK_MONITOR`** | 1 | Convierte el valor votado a °C (ecuación Beta) y lo muestra según el estado: normal, degradado (con aviso del sensor a sustituir) o error. |

---

## 🧠 Máquina de estados

```mermaid
stateDiagram-v2
    direction LR
    [*] --> INIT
    INIT --> NORMAL_MODE : tareas arrancadas
    NORMAL_MODE --> DEGRADED_MODE : falla 1 sensor
    DEGRADED_MODE --> NORMAL_MODE : los 3 vuelven a coincidir
    NORMAL_MODE --> ERROR : fallo crítico
    DEGRADED_MODE --> ERROR : fallo crítico
    ERROR --> [*] : parada controlada de tareas

    note right of ERROR
        "Sensor ERROR. Repare and restart."
    end note
```

| Estado | Qué ocurre |
|:--|:--|
| 🟦 `INIT` | Inicializa NVS, crea los *ring buffers* y lanza las cuatro tareas. |
| 🟩 `NORMAL_MODE` | Los tres sensores coinciden. El monitor muestra `LSB` y temperatura. |
| 🟨 `DEGRADED_MODE` | Un sensor discrepa o está fuera de rango. El votador sigue enmascarándolo y el monitor avisa: **«sustituir el sensor X»**. |
| 🟥 `ERROR` | Dos o más sensores fallan. Se detienen todas las tareas de forma ordenada. |

---

## 🗳️ El votador: mayoría bit a bit

Cada bit del resultado es el que comparten **al menos dos** de los tres sensores. Una máscara descarta los bits menos significativos, que son ruido del ADC:

```c
V = ((a & b) | (a & c) | (b & c)) & mask;
```

Con la máscara por defecto `0x0FC0` se votan solo los **6 bits más significativos** de los 12 del ADC:

```
bit:   11 10  9  8  7  6 | 5  4  3  2  1  0
mask:   1  1  1  1  1  1 | 0  0  0  0  0  0   →  0x0FC0
        └─── se votan ───┘ └── ruido, a 0 ──┘
```

> 💡 Para una votación más fina (descartar solo 3 bits) basta con usar `0x0FF8` en `VOTADOR_MASK`.

---

## 🔍 El comprobador: diagnóstico de fallos

Cada **N = 5** periodos, el comprobador evalúa las tres lecturas en dos fases.

**1️⃣ Rango válido** — una lectura fuera de `[200, 3900]` LSB indica sensor desconectado o en cortocircuito.

**2️⃣ Discrepancias por parejas** (bajo la máscara):

```c
d12 = ((a ^ b) & mask) != 0;
d13 = ((a ^ c) & mask) != 0;
d23 = ((b ^ c) & mask) != 0;
```

| Fuera de rango | d12 | d13 | d23 | Diagnóstico | Estado |
|:--:|:--:|:--:|:--:|:--|:--:|
| ninguno | ✅ | ✅ | ✅ | Todo correcto | 🟩 `NORMAL_MODE` |
| ninguno | ❌ | ❌ | ✅ | Falla el **sensor 1** | 🟨 `DEGRADED_MODE` |
| ninguno | ❌ | ✅ | ❌ | Falla el **sensor 2** | 🟨 `DEGRADED_MODE` |
| ninguno | ✅ | ❌ | ❌ | Falla el **sensor 3** | 🟨 `DEGRADED_MODE` |
| ninguno | ❌ | ❌ | ❌ | Discrepan los tres | 🟥 `ERROR` |
| 1 sensor | — | — | — | Ese sensor, si los otros dos coinciden | 🟨 `DEGRADED_MODE` |
| 1 sensor | — | — | — | Los otros dos no coinciden | 🟥 `ERROR` |
| ≥ 2 sensores | — | — | — | Fallo crítico | 🟥 `ERROR` |

<sub>✅ = coinciden · ❌ = discrepan</sub>

---

## 🔌 Hardware

Cada termistor se monta como divisor de tensión alimentado desde un GPIO:

```
   GPIO de alimentación
          │
       [ NTC ]   ← termistor 10 kΩ (β = 3950)
          │
          ├──────────► ADC IN
          │
       [ 10K ]   ← resistencia fija
          │
         GND
```

| Termistor | Entrada ADC | Canal | GPIO alimentación |
|:--:|:--:|:--:|:--:|
| **T1** | `GPIO34` | `ADC1_CH6` | `GPIO25` |
| **T2** | `GPIO35` | `ADC1_CH7` | `GPIO15` |
| **T3** | `GPIO32` | `ADC1_CH4` | `GPIO26` |

**Material:** 1× ESP32 DevKit · 3× NTC 10 kΩ · 3× resistencia 10 kΩ · protoboard y cables.

---

## ⚙️ Configuración

Todo se ajusta en [`include/config.h`](include/config.h) y en los argumentos de [`src/main.c`](src/main.c):

| Parámetro | Valor | Descripción |
|:--|:--:|:--|
| `VOTADOR_MASK` | `0x0FC0` | Bits que participan en la votación y la comparación |
| `SENSOR_LSB_MIN` / `MAX` | `200` / `3900` | Rango válido de lectura del ADC |
| Frecuencia de muestreo | `1 Hz` | `task_sensor_args.freq` |
| `N` (periodos) | `5` | Cada cuántos periodos actúa el comprobador |
| `BUFFER_SIZE` | `2048` | Tamaño de cada *ring buffer* |
| Pila de tareas | `4096` | `TASK_*_STACK_SIZE` |

---

## 🚀 Compilar y flashear

Con [PlatformIO](https://platformio.org/) (entorno `esp32dev`, `espressif32@6.10.0`):

```bash
# Compilar
pio run

# Flashear el ESP32
pio run -t upload

# Abrir el monitor serie (115200 baudios)
pio device monitor
```

### 📟 Salida esperada

```text
I (1234) STF_P1:main: State: NORMAL_MODE
I (2234) STF_P1:task_monitor: NORMAL_MODE: LSB = 1984 | T = 24.61 ºC
I (3234) STF_P1:task_monitor: NORMAL_MODE: LSB = 1984 | T = 24.61 ºC
W (6234) STF_P1:main: State: DEGRADED_MODE
W (7234) STF_P1:task_monitor: DEGRADED_MODE: LSB = 1984 | T = 24.61 ºC
W (7234) STF_P1:task_monitor: AVISO: sustituir el sensor 2
E (9234) STF_P1:task_monitor: === FALLO CRITICO: discrepancia entre los tres sensores. Sistema detenido ===
E (9434) STF_P1:main: State: ERROR
E (9634) STF_P1:main: Sensor ERROR. Repare and restart.
```

<sub>Valores ilustrativos.</sub>

---

## 📁 Estructura del proyecto

```
Practica2-STF/
├── 📄 platformio.ini          # Entorno PlatformIO (esp32dev + ESP-IDF)
├── 📄 CMakeLists.txt
├── 📂 include/
│   ├── config.h               # Pines, máscaras, umbrales, estados y mensajes
│   ├── system.h               # Framework de máquina de estados y tareas
│   └── therm.h                # Driver del termistor
└── 📂 src/
    ├── main.c                 # Máquina de estados (INIT/NORMAL/DEGRADED/ERROR)
    ├── system.c               # Implementación del framework
    ├── therm.c                # Lectura ADC, conversión LSB → V → ºC, alimentación
    ├── task_sensor.c          # 🌡️ Muestreo periódico de los 3 termistores
    ├── task_votador.c         # 🗳️ Votación mayoritaria bit a bit
    ├── task_comprobador.c     # 🔍 Diagnóstico de fallos
    └── task_monitor.c         # 🖥️ Salida por consola
```

---

## 👥 Créditos

- **Framework base** (`system.c/h`, plantillas de tareas): Dr. Fernando León — Universidad de Córdoba.
- **Desarrollo de la práctica**: equipo de STF.

<div align="center">

---

Distribuido bajo licencia **GNU GPL v3** o posterior.

<sub>Hecho con ☕ y tres termistores que no siempre se ponen de acuerdo.</sub>

</div>
