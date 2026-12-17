/**********************************************************************
* ARCHIVO : system.c
*
* QUÉ ES :
*       La parte interna de la herramienta de máquina de estados y tareas
*       (ver system.h para la explicación general y cómo se usa).
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* AUTOR :    Dr. Fernando Leon (fernando.leon@uco.es) University of Cordoba
******************************************************************************/

#include <string.h>          // operaciones con textos (copiar, unir)

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>

#include <esp_event.h>       // el tablón de avisos
#include <esp_log.h>         // escribir mensajes en el registro (log)

#include "system.h"

// Etiqueta que aparece delante de los mensajes de este archivo en el registro.
static const char *TAG = "system";


// Se ejecuta cada vez que llega al tablón un aviso de cambio de estado:
// apunta el nuevo estado y da la señal de "hay un estado nuevo" para que la
// máquina de estados ejecute el bloque correspondiente.
static void __on_sys_state_change(void* handler_arg, esp_event_base_t base, int32_t id, void* ptr)
{
	system_t *system = (system_t *) handler_arg;
	xSemaphoreTake(system->sys_st_mutex, 0);
	system->sys_state = id;                    // el número del aviso es el nuevo estado
	xSemaphoreGive(system->sys_new_state);     // "hay un estado nuevo"
	xSemaphoreGive(system->sys_st_mutex);
}

// Crea el sistema: sus señales, su nombre y su tablón de avisos.
void system_create(system_t* sys, const char* id)
{
	char evt_loop_task_name[32] = "";

	// Señales internas (empiezan "sin dar").
	sys->sys_st_mutex = xSemaphoreCreateBinary();
	sys->sys_new_state = xSemaphoreCreateBinary();
	sys->sys_nstates = 0;

	// Nombre del sistema (debe tener menos de 16 letras).
	strcpy(sys->sys_id, id);

	// Tablón de avisos. Lo atiende una tarea propia que se llama
	// "<nombre>__evt_loop_task", con hueco para 5 avisos pendientes.
	strcat(evt_loop_task_name, id);
	strcat(evt_loop_task_name, "__evt_loop_task");
	sys->sys_evt_loop_args.queue_size = 5;
	sys->sys_evt_loop_args.task_name = evt_loop_task_name;
	sys->sys_evt_loop_args.task_priority = uxTaskPriorityGet(NULL);
	sys->sys_evt_loop_args.task_stack_size = 3072;
	sys->sys_evt_loop_args.task_core_id = tskNO_AFFINITY;   // en cualquier núcleo
	esp_event_loop_create(&(sys->sys_evt_loop_args), &(sys->sys_evt_loop));
}

// Da de alta un estado: a partir de ahora, un aviso con ese número en el
// tablón provocará el cambio a ese estado.
void system_register_state(system_t *sys, uint8_t st)
{
	esp_event_handler_register_with(sys->sys_evt_loop, (esp_event_base_t) sys->sys_id, st, __on_sys_state_change, sys);
	sys->sys_nstates+=1;
}

// Fija el estado inicial y da la señal de "hay un estado nuevo" para que la
// máquina de estados empiece ejecutando ese estado.
void system_set_default_state(system_t *sys, uint8_t default_st)
{
	sys->sys_state = default_st;
	if (!uxSemaphoreGetCount(sys->sys_new_state))
		xSemaphoreGive(sys->sys_new_state);
}

// Preparación común a las dos formas de arrancar una tarea.
static void __system_task_start(system_t *sys, system_task_t *task, void* args)
{
	// La tarea pertenece a este sistema.
	task->system = sys;

	// Señal de "sigue funcionando": se crea y se pone. Cuando alguien la
	// quite, el bucle TASK_LOOP de la tarea terminará.
	task->sys_task_stop = xSemaphoreCreateBinary();
	xSemaphoreGive(task->sys_task_stop);

	// Datos que recibirá la tarea.
	task->sys_task_args = args;
}

// Arranca una tarea en cualquier núcleo.
void system_task_start(system_t *sys, system_task_t *task, TaskFunction_t function, const char * const name, configSTACK_DEPTH_TYPE stack_depth, void* args, UBaseType_t priority)
{

	__system_task_start(sys, task, args);

	// Se pide a FreeRTOS que cree la tarea.
	xTaskCreate( function, name, stack_depth, task, priority, &(task->sys_task_handler));

	// Si no se ha podido crear (por falta de memoria), el programa se detiene aquí.
	configASSERT(task->sys_task_handler);
}


// Arranca una tarea en el núcleo indicado.
void system_task_start_in_core(system_t *sys, system_task_t *task, TaskFunction_t function, const char * const name, configSTACK_DEPTH_TYPE stack_depth, void* args, UBaseType_t priority, BaseType_t coreid)
{
	__system_task_start(sys, task, args);

	// Igual que la anterior, pero fijando el núcleo.
	xTaskCreatePinnedToCore( function, name, stack_depth, task, priority, &task->sys_task_handler, coreid);
	configASSERT(task->sys_task_handler );
}

// Detiene una tarea.
void system_task_stop(system_t *sys, system_task_t *task, uint16_t timeout_ms)
{

	// 1) Se quita la señal de "sigue funcionando": la tarea saldrá de su
	//    bucle al terminar la vuelta en curso.
	assert(xSemaphoreTake(task->sys_task_stop, pdMS_TO_TICKS(10)) == pdTRUE);
	// 2) Se espera a que la tarea devuelva la señal (lo hace TASK_END) como
	//    confirmación de que ha parado. Si no lo hace a tiempo, se avisa.
	if (xSemaphoreTake(task->sys_task_stop, pdMS_TO_TICKS(timeout_ms)) != pdTRUE)
	{
		ESP_LOGW(TAG, "Task stop timeout");
	}
	// 3) En cualquier caso se elimina la tarea y se borran sus datos de control.
	vTaskDelete(task->sys_task_handler);
	task->sys_task_handler = NULL;
	vSemaphoreDelete(task->sys_task_stop);
	task->sys_task_args = NULL;
	task-> system = NULL;
}
