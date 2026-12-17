/******************************************************************************
* ARCHIVO : main.c
*
* QUÉ HACE :
*       El punto de partida del programa (app_main) y la máquina de estados.
*
*       Al encender, prepara el sistema (estado INIT): comprueba que todo
*       funciona, recupera el checkpoint si existe y arranca las tareas.
*       A partir de ahí el sistema va cambiando de estado según lo que pidan
*       el comprobador y el supervisor:
*
*         INIT ──comprobaciones OK, sin checkpoint──────► NORMAL_MODE
*         INIT ──comprobaciones OK, con checkpoint──────► RECOVERY_MODE
*         INIT ──comprobaciones con fallo───────────────► ERROR
*         NORMAL_MODE ⇄ DEGRADED_MODE                     (comprobador, como en la P1)
*         NORMAL/DEGRADED ──tarea colgada / examen mal──► RECOVERY_MODE (supervisor)
*         RECOVERY_MODE ──todas laten y examen bien─────► NORMAL_MODE   (supervisor)
*         cualquiera ──fallo grave de sensores o tarea perdida──► ERROR
*
*       Cada cambio se escribe en el registro como
*       "[EST] ANTERIOR -> NUEVO (motivo)" y se envía por telemetría.
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* AUTOR :    Dr. Fernando Leon (fernando.leon@uco.es) University of Cordoba
*            Ampliado para la P2 por el equipo de prácticas de STF.
******************************************************************************/

#include <stdio.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/ringbuf.h>
#include <freertos/semphr.h>

#include <esp_log.h>
#include <esp_event.h>
#include <esp_timer.h>
#include <nvs_flash.h>          // memoria permanente (NVS)
#include <driver/gpio.h>        // pines (para el LED)
#include <driver/uart.h>        // puerto serie del cable USB
#include <driver/uart_vfs.h>

#include "config.h"
#include "system.h"
#include "supervision.h"
#include "checkpoint.h"
#include "telemetria.h"

static const char *TAG = "STF_P2:main";

// El sistema, las tareas y los buzones. Se declaran fuera de app_main
// ("static") para que existan durante toda la vida del programa: las tareas
// guardan la dirección de sus datos y el supervisor necesita poder
// reiniciarlas con esos mismos datos.
static system_t sys_stf;

static system_task_t task_sensor;
static system_task_t task_monitor;
static system_task_t task_comprobador;
static system_task_t task_votador;
static system_task_t task_telemetria;
static system_task_t task_supervisor;
static system_task_t task_comandos;

// Buzones de la P1: uno para el Monitor, otro para el Comprobador y otro
// para el Votador.
static RingbufHandle_t rbuf_monitor;
static RingbufHandle_t rbuf_comprobador;
static RingbufHandle_t rbuf_votador;

// Datos que recibe cada tarea al arrancar.
static task_monitor_args_t     task_monitor_args;
static task_comprobador_args_t task_comprobador_args;
static task_votador_args_t     task_votador_args;
static task_sensor_args_t      task_sensor_args;
static task_supervisor_args_t  task_supervisor_args;

// Fichas de las tareas vigiladas (lo que el supervisor necesita para reiniciarlas).
static tarea_desc_t tareas[N_TAREAS_VIGILADAS];

// Arranca una tarea vigilada a partir de su ficha. Se le apunta un latido
// "de cortesía" para que el supervisor no la dé por colgada antes de que
// tenga tiempo de latir por primera vez.
static void arrancar(tarea_id_t id)
{
    tarea_desc_t *d = &tareas[id];
    latido_ultimo_us[id] = esp_timer_get_time();
    system_task_start_in_core(&sys_stf, d->task, d->fn, d->nombre, d->stack, d->args, 0, d->core);
}

// Detiene una tarea, si está en marcha.
static void parar(system_task_t *t, uint16_t timeout_ms)
{
    if (system_task_alive(&sys_stf, t)) {
        system_task_stop(&sys_stf, t, timeout_ms);
    }
}

// Deja constancia de un cambio de estado (registro y telemetría) y actualiza
// el LED. "anterior" se actualiza al nuevo estado para el siguiente cambio.
static void registrar_estado(uint8_t *anterior, uint8_t nuevo)
{
    int64_t t = esp_timer_get_time();     // momento del cambio
    const char *m = estado_motivo();      // motivo que dio quien lo pidió

    // Se escribe con más o menos alarma según el estado: ERROR en rojo
    // (ESP_LOGE), NORMAL como información (ESP_LOGI) y el resto como aviso.
    if (nuevo == ERROR) {
        ESP_LOGE(TAG, "[EST] %s -> %s (%s) t=%lld us", estado_nombre(*anterior), estado_nombre(nuevo), m, (long long) t);
    } else if (nuevo == NORMAL_MODE) {
        ESP_LOGI(TAG, "[EST] %s -> %s (%s) t=%lld us", estado_nombre(*anterior), estado_nombre(nuevo), m, (long long) t);
    } else {
        ESP_LOGW(TAG, "[EST] %s -> %s (%s) t=%lld us", estado_nombre(*anterior), estado_nombre(nuevo), m, (long long) t);
    }
    telemetria_enviar(TLM_EST, "%s,%s,%s", estado_nombre(*anterior), estado_nombre(nuevo), m);

    // LED encendido en cualquier estado que no sea NORMAL_MODE.
    gpio_set_level(LED_ESTADO_PIN, nuevo != NORMAL_MODE);
    *anterior = nuevo;
}

// Aquí empieza el programa cuando se enciende el ESP32.
void app_main(void)
{
    ESP_LOGI(TAG, "Starting STF_P2 system");
    system_create(&sys_stf, SYS_NAME);
    sistema = &sys_stf;   // para que el resto del programa pueda usarlo

    // Estados posibles y estado inicial.
    system_register_state(&sys_stf, INIT);
    system_register_state(&sys_stf, NORMAL_MODE);
    system_register_state(&sys_stf, DEGRADED_MODE);
    system_register_state(&sys_stf, RECOVERY_MODE);
    system_register_state(&sys_stf, ERROR);
    system_set_default_state(&sys_stf, INIT);

    // LED de estado: pin de salida, encendido mientras se arranca.
    gpio_reset_pin(LED_ESTADO_PIN);
    gpio_set_direction(LED_ESTADO_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(LED_ESTADO_PIN, 1);

    // Buzones de la P1.
    rbuf_monitor = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);
    rbuf_comprobador = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);
    rbuf_votador = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);

    // Datos de cada tarea: con qué buzones trabaja y con qué ajustes.
    // El Sensor mide 1 vez por segundo y avisa al Comprobador cada 5 medidas.
    task_monitor_args = (task_monitor_args_t) {&rbuf_monitor};
    task_comprobador_args = (task_comprobador_args_t) {&rbuf_comprobador, &rbuf_monitor, VOTADOR_MASK};
    task_votador_args = (task_votador_args_t) {&rbuf_votador, &rbuf_monitor, VOTADOR_MASK};
    task_sensor_args = (task_sensor_args_t) {&rbuf_monitor, &rbuf_comprobador, &rbuf_votador, 1, 5};
    task_supervisor_args = (task_supervisor_args_t) {tareas, VOTADOR_MASK};

    // Fichas de las tareas vigiladas: datos de control, función, nombre,
    // memoria, datos de arranque y núcleo.
    tareas[T_SENSOR]      = (tarea_desc_t) {&task_sensor, TASK_SENSOR, "TASK_SENSOR", TASK_SENSOR_STACK_SIZE, &task_sensor_args, CORE0};
    tareas[T_VOTADOR]     = (tarea_desc_t) {&task_votador, TASK_VOTADOR, "TASK_VOTADOR", TASK_VOTADOR_STACK_SIZE, &task_votador_args, CORE1};
    tareas[T_COMPROBADOR] = (tarea_desc_t) {&task_comprobador, TASK_COMPROBADOR, "TASK_COMPROBADOR", TASK_COMPROBADOR_STACK_SIZE, &task_comprobador_args, CORE1};
    tareas[T_MONITOR]     = (tarea_desc_t) {&task_monitor, TASK_MONITOR, "TASK_MONITOR", TASK_MONITOR_STACK_SIZE, &task_monitor_args, CORE1};
    tareas[T_TELEMETRIA]  = (tarea_desc_t) {&task_telemetria, TASK_TELEMETRIA, "TASK_TELEMETRIA", TASK_TELEMETRIA_STACK_SIZE, NULL, CORE1};

    uint8_t anterior = INIT;   // estado anterior, para escribir "ANTERIOR -> NUEVO"
    esp_err_t ret;

    // La máquina de estados: cada vez que cambia el estado se ejecuta una
    // vez el bloque de ese estado (ver system.h).
    STATE_MACHINE(sys_stf)
    {
        STATE_MACHINE_BEGIN();

        STATE(INIT)
        {
            STATE_BEGIN();
            ESP_LOGI(TAG, "State: INIT");

            // Se prepara la memoria permanente. Si está llena o tiene un
            // formato antiguo, se borra y se prepara de nuevo.
            ret = nvs_flash_init();
            if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND)
            {
                ESP_ERROR_CHECK(nvs_flash_erase());
                ESP_ERROR_CHECK(nvs_flash_init());
            }

            // Se instala el controlador del puerto serie para poder RECIBIR
            // órdenes por el cable USB (por defecto solo se puede escribir).
            if (!uart_is_driver_installed(UART_NUM_0)) {
                ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 256, 0, 0, NULL, 0));
                uart_vfs_dev_use_driver(UART_NUM_0);
            }

            // Telemetría y órdenes van primero, para que todo lo que pase
            // durante el arranque quede registrado.
            telemetria_init();
            arrancar(T_TELEMETRIA);
            system_task_start_in_core(&sys_stf, &task_comandos, TASK_COMANDOS, "TASK_COMANDOS",
                                      TASK_COMANDOS_STACK_SIZE, NULL, 1, CORE0);

            // Parte 1: por qué se reinició el chip, y test de arranque.
            reset_registrar();
            ESP_ERROR_CHECK(checkpoint_init());
            if (!post_ejecutar(VOTADOR_MASK)) {
                // Si algún examen falla, no se arranca nada más.
                estado_solicitar(ERROR, "POST fallido");
                STATE_END();
            }

            // Partes 2 y 3: se recupera el checkpoint (tres copias votadas).
            ckpt_recuperacion_t rec = checkpoint_recuperar();

            // Se arrancan las tareas de la P1.
            ESP_LOGI(TAG, "starting tasks...");
            arrancar(T_MONITOR);
            arrancar(T_COMPROBADOR);
            arrancar(T_VOTADOR);
            arrancar(T_SENSOR);

            // Y el supervisor, con más prioridad que las demás (2) para que
            // pueda actuar aunque otra tarea esté acaparando el procesador.
            system_task_start_in_core(&sys_stf, &task_supervisor, TASK_SUPERVISOR, "TASK_SUPERVISOR",
                                      TASK_SUPERVISOR_STACK_SIZE, &task_supervisor_args, 2, CORE0);
            ESP_LOGI(TAG, "Done");

            // Si se recuperó un checkpoint, se empieza en RECOVERY_MODE hasta
            // comprobar que todo funciona; si no, directamente en NORMAL_MODE.
            if (rec.recuperado) {
                estado_solicitar(RECOVERY_MODE, "reanudacion desde checkpoint");
            } else {
                estado_solicitar(NORMAL_MODE, "arranque en frio");
            }

            STATE_END();
        }

        // En NORMAL, DEGRADED y RECOVERY solo se anota el cambio: el trabajo
        // lo hacen las tareas, que consultan el estado actual.
        STATE(NORMAL_MODE)
        {
            STATE_BEGIN();
            registrar_estado(&anterior, NORMAL_MODE);
            STATE_END();
        }

        STATE(DEGRADED_MODE)
        {
            STATE_BEGIN();
            registrar_estado(&anterior, DEGRADED_MODE);
            STATE_END();
        }

        STATE(RECOVERY_MODE)
        {
            STATE_BEGIN();
            registrar_estado(&anterior, RECOVERY_MODE);
            STATE_END();
        }

        STATE(ERROR)
        {
            STATE_BEGIN();
            registrar_estado(&anterior, ERROR);

            // Parada ordenada. Primero el supervisor, para que no intente
            // reiniciar las tareas que se están deteniendo.
            parar(&task_supervisor, TASK_SUPERVISOR_TIMEOUT_MS);
            parar(&task_sensor, TASK_SENSOR_TIMEOUT_MS);
            parar(&task_votador, TASK_VOTADOR_TIMEOUT_MS);
            parar(&task_comprobador, TASK_COMPROBADOR_TIMEOUT_MS);
            parar(&task_monitor, TASK_MONITOR_TIMEOUT_MS);

            // La telemetría y las órdenes siguen funcionando: permiten ver
            // el estado y reiniciar el chip con "!inject reset".
            ESP_LOGE(TAG, "Sensor ERROR. Repare and restart.");

            STATE_END();
        }

        STATE_MACHINE_END();
    }
}
