/******************************************************************************
* FILENAME : config.h
*
* DESCRIPTION :
*       Configuración global de la Práctica 2 (STF): pines, máscaras, umbrales,
*       estados de la máquina, mensajes entre tareas y parámetros de las
*       tareas. La P2 parte del sistema TMR de la P1 y añade detección de
*       fallos de software (latidos, watchdog, POST), telemetría con CRC16,
*       checkpointing en NVS con triple copia votada e inyección de fallos.
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* AUTHOR :   Dr. Fernando Leon (fernando.leon@uco.es) University of Cordoba
*            Ampliado para la P2 por el equipo de prácticas de STF.
******************************************************************************/

#ifndef __CONFIG_H__
#define __CONFIG_H__

// freertos
#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>

// esp
#include <hal/adc_types.h>
#include <driver/gpio.h>

// propias
#include "system.h"

// Abstracciones para facilitar la legibilidad
#define CORE0 0
#define CORE1 1

/* ------------------------------------------------------------------------- */
/* Mensajes entre tareas (heredados de la P1)                                */
/* ------------------------------------------------------------------------- */

// Etiquetas para saber el origen del mensaje en el Monitor
typedef enum {
    MSG_FROM_SENSOR,
    MSG_FROM_COMPROBADOR,
    MSG_FROM_VOTADOR
} msg_source_t;

// Valores del campo sensor_defectuoso
#define SENSOR_NINGUNO  0     // Todos los sensores funcionan
                              // 1, 2 o 3 = número del sensor defectuoso
#define SENSOR_CRITICO  0xFF  // Discrepancia entre los tres sensores

// Rango válido de lectura del ADC (12 bits).
// Fuera de este rango el sensor se considera desconectado o averiado.
#define SENSOR_LSB_MIN  200
#define SENSOR_LSB_MAX  3900

// Estructura unificada para la tarea Monitor
typedef struct {
    msg_source_t source;
    union {
        struct {
            float temp1;
            float temp2;
            float temp3;
        };
        uint8_t sensor_defectuoso;
        uint16_t lsb_votado;
    } payload;
} monitor_msg_t;

// Sensor -> Comprobador: las tres lecturas en binario crudo
typedef struct {
    uint16_t temp1;
    uint16_t temp2;
    uint16_t temp3;
} sensor_to_comprobador_msg_t;

// Sensor -> Votador
typedef struct {
    uint16_t temp1;
    uint16_t temp2;
    uint16_t temp3;
} sensor_to_votador_msg_t;

/* ------------------------------------------------------------------------- */
/* Máquina de estados                                                         */
/* ------------------------------------------------------------------------- */

#define SYS_NAME "STF P2 System"

// >>> P2: se añade RECOVERY_MODE (reanudación tras reset o reinicio de una tarea)
enum {
    INIT,
    NORMAL_MODE,
    DEGRADED_MODE,
    RECOVERY_MODE,
    ERROR
};

/* ------------------------------------------------------------------------- */
/* Hardware                                                                   */
/* ------------------------------------------------------------------------- */

// Termistores (mismo montaje que la P1)
#define THERMISTOR_ADC_UNIT     ADC_UNIT_1
#define THERMISTOR_ADC_CHANNEL  ADC_CHANNEL_6   // GPIO34
#define THERMISTOR_POWER_PIN    GPIO_NUM_25
#define THERMISTOR2_ADC_CHANNEL ADC_CHANNEL_7   // GPIO35
#define THERMISTOR2_POWER_PIN   GPIO_NUM_15
#define THERMISTOR3_ADC_CHANNEL ADC_CHANNEL_4   // GPIO32
#define THERMISTOR3_POWER_PIN   GPIO_NUM_26

// >>> P2: LED de la placa. Encendido = el sistema no está en NORMAL_MODE
#define LED_ESTADO_PIN          GPIO_NUM_2

/* ------------------------------------------------------------------------- */
/* Parámetros de tolerancia a fallos (P2)                                     */
/* ------------------------------------------------------------------------- */

// Latidos: cada tarea vigilada late al menos una vez por segundo (T = 1 s).
// Si una tarea no late en 3T, el supervisor la da por colgada.
#define HB_TIMEOUT_MS           3000
#define SUP_PERIODO_MS          500     // Periodo de revisión del supervisor
#define SUP_MAX_REINICIOS       3       // Reinicios de una tarea antes de ERROR
#define KAT_PERIODO_MS          5000    // Test de respuesta conocida en marcha

// Checkpoint: se guarda cada CKPT_CADA_N muestras votadas, en 3 copias
#define CKPT_CADA_N             10
#define CKPT_VERSION            2

/* ------------------------------------------------------------------------- */
/* Buffers y tareas                                                           */
/* ------------------------------------------------------------------------- */

#define BUFFER_SIZE  2048
#define BUFFER_TYPE  RINGBUF_TYPE_NOSPLIT

// Identificadores de las tareas vigiladas por el supervisor
typedef enum {
    T_SENSOR,
    T_VOTADOR,
    T_COMPROBADOR,
    T_MONITOR,
    T_TELEMETRIA,
    N_TAREAS_VIGILADAS
} tarea_id_t;

// Descriptor de una tarea: lo necesario para poder reiniciarla
typedef struct {
    system_task_t *task;
    TaskFunction_t fn;
    const char *nombre;
    uint32_t stack;
    void *args;
    BaseType_t core;
} tarea_desc_t;

// SENSOR
SYSTEM_TASK(TASK_SENSOR);
typedef struct
{
    RingbufHandle_t* rbuf_monitor;     // Puntero al buffer del monitor
    RingbufHandle_t* rbuf_comprobador; // Puntero al buffer del comprobador
    RingbufHandle_t* rbuf_votador;     // Puntero al buffer del votador
    uint8_t freq;                      // Frecuencia de muestreo
    uint8_t n_periods;                 // N periodos para activar el comprobador
} task_sensor_args_t;
#define TASK_SENSOR_TIMEOUT_MS 2000
#define TASK_SENSOR_STACK_SIZE 4096

// COMPROBADOR
SYSTEM_TASK(TASK_COMPROBADOR);
typedef struct
{
    RingbufHandle_t* rbuf_in;
    RingbufHandle_t* rbuf_out;
    uint16_t mask;             // Bits que se comparan entre sensores
} task_comprobador_args_t;
#define TASK_COMPROBADOR_TIMEOUT_MS 2000
#define TASK_COMPROBADOR_STACK_SIZE 4096

// VOTADOR
SYSTEM_TASK(TASK_VOTADOR);
typedef struct
{
    RingbufHandle_t* rbuf_in;  // Viene del sensor
    RingbufHandle_t* rbuf_out; // Va hacia el monitor
    uint16_t mask;             // Bits que participan en la votación
} task_votador_args_t;
#define TASK_VOTADOR_TIMEOUT_MS 2000
#define TASK_VOTADOR_STACK_SIZE 4096
// 12 bits del ADC, se descartan los 6 menos significativos (N=6). Para N=3 usar 0x0FF8.
#define VOTADOR_MASK 0x0FC0

// MONITOR
SYSTEM_TASK(TASK_MONITOR);
typedef struct
{
    RingbufHandle_t* rbuf;
} task_monitor_args_t;
#define TASK_MONITOR_TIMEOUT_MS 2000
#define TASK_MONITOR_STACK_SIZE 4096

// >>> P2: TELEMETRIA
SYSTEM_TASK(TASK_TELEMETRIA);
#define TASK_TELEMETRIA_TIMEOUT_MS 2000
#define TASK_TELEMETRIA_STACK_SIZE 4096

// >>> P2: SUPERVISOR
SYSTEM_TASK(TASK_SUPERVISOR);
typedef struct
{
    tarea_desc_t *tareas;      // Tabla de tareas vigiladas (N_TAREAS_VIGILADAS)
    uint16_t mask;             // Máscara para los tests de respuesta conocida
} task_supervisor_args_t;
#define TASK_SUPERVISOR_TIMEOUT_MS 2000
#define TASK_SUPERVISOR_STACK_SIZE 4096

// >>> P2: COMANDOS (inyección de fallos por el puerto serie)
SYSTEM_TASK(TASK_COMANDOS);
#define TASK_COMANDOS_TIMEOUT_MS 2000
#define TASK_COMANDOS_STACK_SIZE 4096

#endif
