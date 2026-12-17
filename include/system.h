/***********************************************************************
* ARCHIVO : system.h
*
* QUÉ ES :
*       Herramienta de la asignatura para organizar el programa como una
*       "máquina de estados": el sistema siempre está en un estado (arrancando,
*       normal, degradado...) y cambia de uno a otro cuando ocurre algo.
*
*       También permite crear tareas que se pueden detener de forma ordenada:
*       en lugar de "matar" una tarea de golpe, se le pide que pare, termina
*       lo que estaba haciendo y avisa de que ha terminado.
*
* CÓMO SE USA (resumen) :
*       - system_create(): crea el sistema.
*       - system_register_state(): da de alta cada estado posible.
*       - system_set_default_state(): elige el estado inicial.
*       - system_task_start() / system_task_start_in_core(): arranca una tarea.
*       - system_task_stop(): pide a una tarea que pare y espera a que lo haga.
*       - STATE_MACHINE, STATE(...), etc.: atajos para escribir la máquina de
*         estados (ver main.c).
*       - SYSTEM_TASK, TASK_BEGIN, TASK_LOOP, TASK_END: atajos para escribir
*         una tarea (ver cualquier archivo task_*.c).
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* AUTOR :    Dr. Fernando Leon (fernando.leon@uco.es) University of Cordoba
******************************************************************************/

#ifndef __SYSTEM_H__
#define __SYSTEM_H__

// Piezas de FreeRTOS: tareas y semáforos (ver la explicación más abajo).
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>

// Bucle de eventos de ESP-IDF: un "tablón de avisos" al que se envían
// peticiones de cambio de estado y que las atiende de una en una.
#include <esp_event.h>

// Un "semáforo" en programación es una señal que una tarea puede coger o
// soltar. Sirve para avisar ("ya está") o para turnarse ("ahora me toca a mí").

// Datos de un sistema (una máquina de estados).
typedef struct
{
	char sys_id[16];                          // nombre del sistema
	SemaphoreHandle_t sys_st_mutex;          // turno para cambiar el estado
	SemaphoreHandle_t sys_new_state;         // aviso de "hay un estado nuevo"
	uint8_t sys_state;                       // estado actual
	uint8_t sys_nstates;                     // cuántos estados hay registrados
	esp_event_loop_handle_t sys_evt_loop;    // el tablón de avisos del sistema
	esp_event_loop_args_t sys_evt_loop_args; // ajustes de ese tablón
}system_t;

// Datos de control de una tarea.
typedef struct
{
	system_t *system;                 // sistema al que pertenece (vacío si está parada)
	SemaphoreHandle_t sys_task_stop;  // señal de "sigue funcionando"; al quitarla, la tarea para
	TaskHandle_t sys_task_handler;    // identificador de la tarea en FreeRTOS
	void *sys_task_args;              // datos que recibe la tarea al arrancar
}system_task_t;

/**
 * Crea un sistema con el nombre indicado y prepara su tablón de avisos.
 *
 * @param sys  Dónde se guardan los datos del sistema.
 * @param id   Nombre del sistema (menos de 16 letras).
 */
void system_create(system_t* sys, const char* id);

/**
 * Da de alta un estado posible del sistema. Solo se puede cambiar a estados
 * que se hayan dado de alta.
 *
 * @param sys  El sistema.
 * @param st   El estado (por ejemplo NORMAL_MODE).
 */
void system_register_state(system_t *sys, uint8_t st);

/**
 * Elige el estado en el que empieza el sistema y lo pone en marcha.
 *
 * @param sys         El sistema.
 * @param default_st  El estado inicial (en este proyecto, INIT).
 */
void system_set_default_state(system_t *sys, uint8_t default_st);

/**
 * Arranca una tarea en cualquiera de los dos núcleos.
 *
 * @param sys          Sistema al que pertenece la tarea.
 * @param task         Dónde se guardan los datos de control de la tarea.
 * @param function     La función que ejecutará la tarea.
 * @param name         Nombre de la tarea (para los mensajes).
 * @param stack_depth  Memoria de trabajo que se le reserva, en bytes.
 * @param args         Datos que recibe la tarea al empezar.
 * @param priority     Prioridad: si dos tareas quieren el procesador a la vez,
 *                     gana la de número más alto.
 */
void system_task_start(system_t *sys, system_task_t *task, TaskFunction_t function, const char * const name,
					configSTACK_DEPTH_TYPE stack_depth, void* args, UBaseType_t priority);

/**
 * Igual que system_task_start, pero fijando el núcleo (0 o 1) en el que
 * funcionará la tarea.
 *
 * @param coreid  Núcleo en el que se ejecuta la tarea.
 */
void system_task_start_in_core(system_t *sys, system_task_t *task, TaskFunction_t function, const char * const name,
					configSTACK_DEPTH_TYPE stack_depth, void* args, UBaseType_t priority, BaseType_t coreid);

/**
 * Pide a una tarea que se detenga y espera a que lo haga. Si en ese tiempo no
 * se ha detenido (por ejemplo, porque está colgada), se elimina de todas
 * formas. Por eso también sirve para quitar de en medio una tarea bloqueada.
 *
 * @param sys         El sistema.
 * @param task        La tarea que se quiere detener.
 * @param timeout_ms  Tiempo máximo de espera, en milisegundos.
 */
void system_task_stop(system_t *sys, system_task_t *task, uint16_t timeout_ms);

// ¿Está la tarea en marcha? Lo está si sigue apuntando a su sistema
// (al detenerla, ese dato se borra).
#define system_task_alive(sys, task) ((task)->system == (sys))

// ---------------------------------------------------------------------------
// Atajos para escribir la máquina de estados (se usan en main.c).
//
// En la práctica se escribe así:
//
//     STATE_MACHINE(sistema) {
//         STATE_MACHINE_BEGIN();
//         STATE(INIT)        { STATE_BEGIN(); ...lo que se hace al entrar... STATE_END(); }
//         STATE(NORMAL_MODE) { STATE_BEGIN(); ...                          STATE_END(); }
//         STATE_MACHINE_END();
//     }
//
// y funciona como un bucle infinito: cada 100 ms mira si hay un estado nuevo
// y, si lo hay, ejecuta una vez el bloque de ese estado.
// ---------------------------------------------------------------------------
#define STATE_MACHINE(sys) while(1){if(xSemaphoreTake(sys.sys_new_state, pdMS_TO_TICKS(100)) == pdTRUE){switch (sys.sys_state)

#define STATE_MACHINE_BEGIN()

#define STATE(x) case x:

#define STATE_BEGIN()

#define STATE_END() break

#define STATE_MACHINE_END() }}

// ---------------------------------------------------------------------------
// Atajos para escribir una tarea (se usan en los archivos task_*.c).
//
//     SYSTEM_TASK(TASK_EJEMPLO)
//     {
//         TASK_BEGIN();           // obligatorio al principio
//         ...preparación...
//         TASK_LOOP()             // se repite mientras no se pida parar
//         {
//             ...trabajo de cada vuelta...
//         }
//         ...limpieza al parar...
//         TASK_END();             // obligatorio al final
//     }
// ---------------------------------------------------------------------------

// Cabecera de la función de una tarea.
#define SYSTEM_TASK(fn) void fn(void *__ptr)

// Recupera los datos de control de la tarea (la variable "__task").
#define TASK_BEGIN() system_task_t *__task = (system_task_t*) __ptr

// Avisa de que la tarea ya ha parado y se queda esperando a que la eliminen.
#define TASK_END() xSemaphoreGive(__task->sys_task_stop);vTaskDelay(pdMS_TO_TICKS(50)); while(1) vTaskDelay(pdMS_TO_TICKS(50))

// Los datos que recibió la tarea al arrancar.
#define TASK_ARGS __task->sys_task_args

// Bucle principal de la tarea: se repite mientras siga puesta la señal de
// "sigue funcionando". Cuando alguien pide parar, la señal se quita y el
// bucle termina al acabar la vuelta en curso.
#define TASK_LOOP() while(uxSemaphoreGetCount(__task->sys_task_stop))

// Pedir un cambio de estado: se deja el aviso en el tablón del sistema, y la
// máquina de estados lo atiende. La primera forma se usa desde dentro de una
// tarea; la segunda desde cualquier sitio que tenga acceso al sistema.
#define SWITCH_ST_FROM_TASK(new_st)     esp_event_post_to(__task->system->sys_evt_loop, (esp_event_base_t) __task->system->sys_id, new_st, NULL, 0, portMAX_DELAY)
#define SWITCH_ST(sys, new_st) esp_event_post_to((sys)->sys_evt_loop, (esp_event_base_t) (sys)->sys_id, new_st, NULL, 0, portMAX_DELAY)

#endif
