/******************************************************************************
* FILENAME : config.h
*
* DESCRIPTION : 
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* AUTHOR :   Dr. Fernando Leon (fernando.leon@uco.es) University of Cordoba
******************************************************************************/

#ifndef __CONFIG_H__
#define __CONFIG_H__

// freertos
#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>

// esp
#include <hal/adc_types.h>

// propias
#include "system.h"

// Abstracciones para facilitar la legibilidad
#define CORE0 0
#define CORE1 1

// Etiquetas para saber el origen del mensaje en el Monitor
typedef enum {
    MSG_FROM_SENSOR,
    MSG_FROM_COMPROBADOR,
    MSG_FROM_VOTADOR
} msg_source_t;

// >>> NUEVO (P1-3 paso 6): valores del campo sensor_defectuoso
#define SENSOR_NINGUNO  0     // Todos los sensores funcionan
                              // 1, 2 o 3 = número del sensor defectuoso
#define SENSOR_CRITICO  0xFF  // Discrepancia entre los tres sensores

// Rango válido de lectura del ADC (12 bits).
// Fuera de este rango el sensor se considera desconectado o averiado.
#define SENSOR_LSB_MIN  200
#define SENSOR_LSB_MAX  3900

// Estructura unificada para la tarea Monitor
// >>> MODIFICADO (P1-3 paso 6): desviacion (float) se sustituye por sensor_defectuoso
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

// Estructura para comunicación Sensor -> Comprobador
// >>> MODIFICADO (P1-3 paso 6): ahora lleva las tres lecturas en binario crudo
typedef struct {
    uint16_t temp1;
    uint16_t temp2;
    uint16_t temp3;
} sensor_to_comprobador_msg_t;

// Estructura para comunicación Sensor -> Votador
typedef struct {
    uint16_t temp1;
    uint16_t temp2;
    uint16_t temp3;
} sensor_to_votador_msg_t;

// Configuraciones y constantes

// Nombre y estados de la máquina
#define SYS_NAME "STF P1 System"

// --- NUEVO (Apartado 4): Estados de la máquina de estados ---
// Sustituimos SENSOR_LOOP por los 3 modos de operación del sistema
enum{
    INIT,
    NORMAL_MODE,
    DEGRADED_MODE,
    ERROR
};

// --- NUEVO (Apartado 4): Umbrales de desviación (10% y 20%) ---
#define DEVIATION_NORMAL_MAX   0.10f  // 10%
#define DEVIATION_ERROR_MIN    0.20f  // 20%
// --------------------------------------------------------------

// Configuración del termistor
#define THERMISTOR_ADC_UNIT ADC_UNIT_1
#define THERMISTOR_ADC_CHANNEL ADC_CHANNEL_6 // GPIO34
// >>> NUEVO: pin de alimentación del termistor 1
#define THERMISTOR_POWER_PIN GPIO_NUM_25
#define THERMISTOR2_ADC_CHANNEL ADC_CHANNEL_7 // GPIO35
#define THERMISTOR2_POWER_PIN GPIO_NUM_15    // Pin configurado en tu placa
#define THERMISTOR3_ADC_CHANNEL ADC_CHANNEL_4 // GPIO32
// >>> NUEVO: pin de alimentación del termistor 3
#define THERMISTOR3_POWER_PIN GPIO_NUM_26

// Configuración del buffer cíclico
#define BUFFER_SIZE  2048
#define BUFFER_TYPE  RINGBUF_TYPE_NOSPLIT

// Configuración de las tareas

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
// >>> MODIFICADO (P1-3 paso 6): el comprobador recibe también la máscara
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
    uint16_t mask;             // Bits que participan en la votación (1 = participa, 0 = se fuerza a 0)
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

#endif