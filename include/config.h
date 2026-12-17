/******************************************************************************
* ARCHIVO : config.h
*
* QUÉ ES :
*       La "hoja de ajustes" de todo el proyecto. Aquí no hay instrucciones que
*       se ejecuten, solo nombres y valores que el resto de archivos usan:
*       en qué patas (pines) del ESP32 está conectado cada termistor, cada
*       cuánto se hacen las cosas, qué estados puede tener el sistema y qué
*       datos se pasan unas tareas a otras.
*
*       Cambiar un valor aquí cambia el comportamiento de todo el programa sin
*       tener que buscarlo por los demás archivos.
*
* PEQUEÑO GLOSARIO (para leer el resto del código) :
*       - Tarea: un trozo de programa que se ejecuta "a la vez" que los demás.
*         El ESP32 reparte su tiempo entre todas las tareas muy rápidamente,
*         como una persona que atiende varias cosas a ratos muy cortos.
*       - Núcleo (core): el ESP32 tiene dos procesadores (núcleo 0 y núcleo 1),
*         así que de verdad puede ejecutar dos tareas al mismo tiempo.
*       - Buffer cíclico (ring buffer): un buzón donde una tarea deja mensajes
*         y otra los recoge, en el mismo orden en que se dejaron.
*       - LSB: la lectura "en bruto" del convertidor analógico-digital (ADC),
*         un número entre 0 y 4095 que es proporcional a la tensión medida.
*       - Bit: cada una de las cifras (0 o 1) con las que el ordenador guarda
*         un número. 12 bits permiten números de 0 a 4095.
*       - Máscara: un número que indica qué bits se tienen en cuenta y cuáles
*         se ignoran (los bits a 1 cuentan, los bits a 0 se descartan).
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* AUTOR :    Dr. Fernando Leon (fernando.leon@uco.es) University of Cordoba
*            Ampliado para la P2 por el equipo de prácticas de STF.
******************************************************************************/

// Esta pareja de líneas (#ifndef / #define, con su #endif al final del archivo)
// evita que el contenido se lea dos veces si varios archivos lo incluyen.
#ifndef __CONFIG_H__
#define __CONFIG_H__

// "#include" trae definiciones de otros archivos para poder usarlas aquí.
// FreeRTOS es el sistema operativo en tiempo real que reparte el procesador
// entre las tareas; "ringbuf" son los buzones (buffers cíclicos).
#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>

// Definiciones del fabricante (Espressif) para el ADC y los pines (GPIO).
#include <hal/adc_types.h>
#include <driver/gpio.h>

// Definiciones propias: el sistema de estados y tareas de la asignatura.
#include "system.h"

// Nombres más legibles para los dos procesadores del ESP32.
#define CORE0 0
#define CORE1 1

/* ------------------------------------------------------------------------- */
/* Mensajes entre tareas (los mismos que en la P1)                            */
/* ------------------------------------------------------------------------- */

// El Monitor recibe mensajes de varias tareas. Cada mensaje lleva esta
// etiqueta para saber quién lo envía y, por tanto, qué contiene.
typedef enum {
    MSG_FROM_SENSOR,        // viene de la tarea que lee los sensores
    MSG_FROM_COMPROBADOR,   // viene del comprobador (diagnóstico de sensores)
    MSG_FROM_VOTADOR        // viene del votador (la lectura ya votada)
} msg_source_t;

// Posibles resultados del diagnóstico de sensores.
#define SENSOR_NINGUNO  0     // Ningún sensor falla.
                              // 1, 2 o 3 = número del sensor que falla.
#define SENSOR_CRITICO  0xFF  // Fallan varios: no se puede saber cuál está bien.

// Lecturas posibles del ADC: de 0 a 4095. Una lectura por debajo de 200 o por
// encima de 3900 no es una temperatura razonable: significa que el sensor
// está desconectado o en cortocircuito.
#define SENSOR_LSB_MIN  200
#define SENSOR_LSB_MAX  3900

// Forma de los mensajes que recibe el Monitor. "source" dice de quién viene y
// "payload" es el contenido, que según el remitente es una cosa u otra
// (por eso es una "union": las tres opciones ocupan el mismo hueco).
typedef struct {
    msg_source_t source;
    union {
        struct {
            float temp1;
            float temp2;
            float temp3;
        };
        uint8_t sensor_defectuoso;   // si lo envía el comprobador
        uint16_t lsb_votado;         // si lo envía el votador
    } payload;
} monitor_msg_t;

// Mensaje del Sensor al Comprobador: las tres lecturas en bruto (0..4095).
typedef struct {
    uint16_t temp1;
    uint16_t temp2;
    uint16_t temp3;
} sensor_to_comprobador_msg_t;

// Mensaje del Sensor al Votador: también las tres lecturas en bruto.
typedef struct {
    uint16_t temp1;
    uint16_t temp2;
    uint16_t temp3;
} sensor_to_votador_msg_t;

/* ------------------------------------------------------------------------- */
/* Máquina de estados                                                         */
/* ------------------------------------------------------------------------- */

// Nombre interno del sistema.
#define SYS_NAME "STF P2 System"

// Estados en los que puede estar el sistema. En cada momento está en uno solo.
enum {
    INIT,            // Arrancando: comprobaciones iniciales y puesta en marcha.
    NORMAL_MODE,     // Todo funciona: los tres sensores coinciden.
    DEGRADED_MODE,   // Un sensor falla, pero los otros dos siguen dando la medida.
    RECOVERY_MODE,   // Recuperándose: tras un reinicio o mientras se rearranca
                     // una tarea que se había quedado colgada.
    ERROR            // Fallo grave: el sistema se detiene de forma ordenada.
};

/* ------------------------------------------------------------------------- */
/* Conexiones (hardware)                                                      */
/* ------------------------------------------------------------------------- */

// Cada termistor necesita dos pines: una entrada del ADC para medir la tensión
// y un pin de salida (GPIO) que le da corriente solo mientras se mide.
#define THERMISTOR_ADC_UNIT     ADC_UNIT_1      // Convertidor ADC número 1
#define THERMISTOR_ADC_CHANNEL  ADC_CHANNEL_6   // Termistor 1: mide en GPIO34
#define THERMISTOR_POWER_PIN    GPIO_NUM_25     // Termistor 1: se alimenta desde GPIO25
#define THERMISTOR2_ADC_CHANNEL ADC_CHANNEL_7   // Termistor 2: mide en GPIO35
#define THERMISTOR2_POWER_PIN   GPIO_NUM_15     // Termistor 2: se alimenta desde GPIO15
#define THERMISTOR3_ADC_CHANNEL ADC_CHANNEL_4   // Termistor 3: mide en GPIO32
#define THERMISTOR3_POWER_PIN   GPIO_NUM_26     // Termistor 3: se alimenta desde GPIO26

// LED que ya viene en la placa. Encendido = el sistema NO está en NORMAL_MODE,
// para ver de un vistazo que algo no va bien.
#define LED_ESTADO_PIN          GPIO_NUM_2

/* ------------------------------------------------------------------------- */
/* Ajustes de la tolerancia a fallos (P2)                                     */
/* ------------------------------------------------------------------------- */

// "Latido": cada tarea avisa periódicamente de que sigue viva, como el pulso
// de una persona. Todas laten al menos una vez por segundo. Si una tarea pasa
// 3 segundos (3000 ms) sin latir, el supervisor la da por colgada.
#define HB_TIMEOUT_MS           3000
#define SUP_PERIODO_MS          500     // El supervisor revisa los latidos cada medio segundo.
#define SUP_MAX_REINICIOS       3       // Si al reiniciar una tarea 3 veces sigue
                                        // colgada, se da por perdida (ERROR).
#define KAT_PERIODO_MS          5000    // Cada 5 s se le hace al votador un examen
                                        // con respuesta conocida (KAT).

// Checkpoint: "foto" del estado que se guarda en la memoria permanente para no
// perder el trabajo si el chip se reinicia. Se guarda cada 10 medidas.
#define CKPT_CADA_N             10
// Número de versión del formato de la foto. Si algún día cambia el formato,
// las fotos antiguas se reconocen como no válidas.
#define CKPT_VERSION            2

/* ------------------------------------------------------------------------- */
/* Buzones y tareas                                                           */
/* ------------------------------------------------------------------------- */

// Tamaño de cada buzón (2048 bytes) y forma de guardar los mensajes
// ("NOSPLIT": cada mensaje se guarda entero, nunca partido en dos trozos).
#define BUFFER_SIZE  2048
#define BUFFER_TYPE  RINGBUF_TYPE_NOSPLIT

// Número de identificación de cada tarea que vigila el supervisor. El último,
// N_TAREAS_VIGILADAS, no es una tarea: vale 5 y sirve para contar cuántas hay.
typedef enum {
    T_SENSOR,
    T_VOTADOR,
    T_COMPROBADOR,
    T_MONITOR,
    T_TELEMETRIA,
    N_TAREAS_VIGILADAS
} tarea_id_t;

// "Ficha" de una tarea: todo lo que hace falta saber para volver a ponerla en
// marcha si se cuelga (qué función ejecuta, su nombre, cuánta memoria
// necesita, qué datos recibe y en qué núcleo funciona).
typedef struct {
    system_task_t *task;   // datos de control de la tarea
    TaskFunction_t fn;     // la función que ejecuta la tarea
    const char *nombre;    // nombre para los mensajes
    uint32_t stack;        // memoria de trabajo que se le reserva (bytes)
    void *args;            // datos que recibe al arrancar
    BaseType_t core;       // núcleo en el que funciona (0 o 1)
} tarea_desc_t;

// Para cada tarea se declara:
//   - SYSTEM_TASK(nombre): la función que ejecuta la tarea (está en src/).
//   - una estructura "..._args_t" con los datos que recibe al arrancar.
//   - ..._TIMEOUT_MS: cuánto se espera a que se detenga cuando se le pide.
//   - ..._STACK_SIZE: memoria de trabajo que se le reserva.

// SENSOR: lee los tres termistores.
SYSTEM_TASK(TASK_SENSOR);
typedef struct
{
    RingbufHandle_t* rbuf_monitor;     // buzón del Monitor
    RingbufHandle_t* rbuf_comprobador; // buzón del Comprobador
    RingbufHandle_t* rbuf_votador;     // buzón del Votador
    uint8_t freq;                      // medidas por segundo
    uint8_t n_periods;                 // cada cuántas medidas actúa el Comprobador
} task_sensor_args_t;
#define TASK_SENSOR_TIMEOUT_MS 2000
#define TASK_SENSOR_STACK_SIZE 4096

// COMPROBADOR: decide qué sensor falla, si alguno.
SYSTEM_TASK(TASK_COMPROBADOR);
typedef struct
{
    RingbufHandle_t* rbuf_in;  // buzón de entrada (le escribe el Sensor)
    RingbufHandle_t* rbuf_out; // buzón de salida (el del Monitor)
    uint16_t mask;             // bits que se comparan entre sensores
} task_comprobador_args_t;
#define TASK_COMPROBADOR_TIMEOUT_MS 2000
#define TASK_COMPROBADOR_STACK_SIZE 4096

// VOTADOR: combina las tres lecturas en una sola por mayoría.
SYSTEM_TASK(TASK_VOTADOR);
typedef struct
{
    RingbufHandle_t* rbuf_in;  // buzón de entrada (le escribe el Sensor)
    RingbufHandle_t* rbuf_out; // buzón de salida (el del Monitor)
    uint16_t mask;             // bits que participan en la votación
} task_votador_args_t;
#define TASK_VOTADOR_TIMEOUT_MS 2000
#define TASK_VOTADOR_STACK_SIZE 4096
// Máscara de votación. El ADC da 12 bits; los 6 de menor peso cambian con el
// ruido eléctrico, así que se ignoran y solo se votan los 6 de mayor peso.
// 0x0FC0 en binario es 1111 1100 0000. (Para ignorar solo 3 bits: 0x0FF8.)
#define VOTADOR_MASK 0x0FC0

// MONITOR: muestra la temperatura y guarda los checkpoints.
SYSTEM_TASK(TASK_MONITOR);
typedef struct
{
    RingbufHandle_t* rbuf;     // su buzón de entrada
} task_monitor_args_t;
#define TASK_MONITOR_TIMEOUT_MS 2000
#define TASK_MONITOR_STACK_SIZE 4096

// TELEMETRÍA (P2): envía por el cable USB mensajes con número de orden y
// código de comprobación. No necesita datos de arranque.
SYSTEM_TASK(TASK_TELEMETRIA);
#define TASK_TELEMETRIA_TIMEOUT_MS 2000
#define TASK_TELEMETRIA_STACK_SIZE 4096

// SUPERVISOR (P2): vigila que las demás tareas sigan vivas y las reinicia.
SYSTEM_TASK(TASK_SUPERVISOR);
typedef struct
{
    tarea_desc_t *tareas;      // fichas de las tareas vigiladas
    uint16_t mask;             // máscara para el examen del votador
} task_supervisor_args_t;
#define TASK_SUPERVISOR_TIMEOUT_MS 2000
#define TASK_SUPERVISOR_STACK_SIZE 4096

// COMANDOS (P2): lee órdenes escritas por el cable USB para provocar fallos
// a propósito y comprobar que el sistema reacciona bien.
SYSTEM_TASK(TASK_COMANDOS);
#define TASK_COMANDOS_TIMEOUT_MS 2000
#define TASK_COMANDOS_STACK_SIZE 4096

#endif
