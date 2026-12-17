/******************************************************************************
* FILENAME : main.c
*
* DESCRIPTION :
*       Máquina de estados de la P2:
*
*         INIT ──POST OK, sin checkpoint──────────► NORMAL_MODE
*         INIT ──POST OK, checkpoint recuperado───► RECOVERY_MODE
*         INIT ──POST FALLO───────────────────────► ERROR
*         NORMAL_MODE ⇄ DEGRADED_MODE             (comprobador, como en la P1)
*         NORMAL/DEGRADED ──tarea sin latido/KAT──► RECOVERY_MODE (supervisor)
*         RECOVERY_MODE ──todas laten y KAT OK────► NORMAL_MODE   (supervisor)
*         cualquiera ──fallo crítico o tarea irrecuperable──► ERROR
*
*       Cada transición se registra como "[EST] ANTERIOR -> NUEVO (motivo)"
*       y se envía por telemetría (trama EST).
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* AUTHOR :   Dr. Fernando Leon (fernando.leon@uco.es) University of Cordoba
*            Ampliado para la P2 por el equipo de prácticas de STF.
******************************************************************************/

// libc
#include <stdio.h>

// freertos
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/ringbuf.h>
#include <freertos/semphr.h>

// esp-idf
#include <esp_log.h>
#include <esp_event.h>
#include <esp_timer.h>
#include <nvs_flash.h>
#include <driver/gpio.h>
#include <driver/uart.h>
#include <driver/uart_vfs.h>

// propias
#include "config.h"
#include "system.h"
#include "supervision.h"
#include "checkpoint.h"
#include "telemetria.h"

static const char *TAG = "STF_P2:main";

// Sistema, tareas y buffers. Son estáticos porque las tareas guardan punteros
// a sus argumentos y el supervisor necesita poder reiniciarlas.
static system_t sys_stf;

static system_task_t task_sensor;
static system_task_t task_monitor;
static system_task_t task_comprobador;
static system_task_t task_votador;
static system_task_t task_telemetria;
static system_task_t task_supervisor;
static system_task_t task_comandos;

static RingbufHandle_t rbuf_monitor;
static RingbufHandle_t rbuf_comprobador;
static RingbufHandle_t rbuf_votador;

static task_monitor_args_t     task_monitor_args;
static task_comprobador_args_t task_comprobador_args;
static task_votador_args_t     task_votador_args;
static task_sensor_args_t      task_sensor_args;
static task_supervisor_args_t  task_supervisor_args;

static tarea_desc_t tareas[N_TAREAS_VIGILADAS];

static void arrancar(tarea_id_t id)
{
    tarea_desc_t *d = &tareas[id];
    latido_ultimo_us[id] = esp_timer_get_time();
    system_task_start_in_core(&sys_stf, d->task, d->fn, d->nombre, d->stack, d->args, 0, d->core);
}

static void parar(system_task_t *t, uint16_t timeout_ms)
{
    if (system_task_alive(&sys_stf, t)) {
        system_task_stop(&sys_stf, t, timeout_ms);
    }
}

// Registro de cada transición y LED de estado
static void registrar_estado(uint8_t *anterior, uint8_t nuevo)
{
    int64_t t = esp_timer_get_time();
    const char *m = estado_motivo();

    if (nuevo == ERROR) {
        ESP_LOGE(TAG, "[EST] %s -> %s (%s) t=%lld us", estado_nombre(*anterior), estado_nombre(nuevo), m, (long long) t);
    } else if (nuevo == NORMAL_MODE) {
        ESP_LOGI(TAG, "[EST] %s -> %s (%s) t=%lld us", estado_nombre(*anterior), estado_nombre(nuevo), m, (long long) t);
    } else {
        ESP_LOGW(TAG, "[EST] %s -> %s (%s) t=%lld us", estado_nombre(*anterior), estado_nombre(nuevo), m, (long long) t);
    }
    telemetria_enviar(TLM_EST, "%s,%s,%s", estado_nombre(*anterior), estado_nombre(nuevo), m);

    // LED encendido en cualquier estado distinto de NORMAL_MODE
    gpio_set_level(LED_ESTADO_PIN, nuevo != NORMAL_MODE);
    *anterior = nuevo;
}

void app_main(void)
{
    ESP_LOGI(TAG, "Starting STF_P2 system");
    system_create(&sys_stf, SYS_NAME);
    sistema = &sys_stf;

    system_register_state(&sys_stf, INIT);
    system_register_state(&sys_stf, NORMAL_MODE);
    system_register_state(&sys_stf, DEGRADED_MODE);
    system_register_state(&sys_stf, RECOVERY_MODE);
    system_register_state(&sys_stf, ERROR);
    system_set_default_state(&sys_stf, INIT);

    // LED de estado
    gpio_reset_pin(LED_ESTADO_PIN);
    gpio_set_direction(LED_ESTADO_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(LED_ESTADO_PIN, 1);

    // Buffers cíclicos de la P1
    rbuf_monitor = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);
    rbuf_comprobador = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);
    rbuf_votador = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);

    // Argumentos de las tareas
    task_monitor_args = (task_monitor_args_t) {&rbuf_monitor};
    task_comprobador_args = (task_comprobador_args_t) {&rbuf_comprobador, &rbuf_monitor, VOTADOR_MASK};
    task_votador_args = (task_votador_args_t) {&rbuf_votador, &rbuf_monitor, VOTADOR_MASK};
    task_sensor_args = (task_sensor_args_t) {&rbuf_monitor, &rbuf_comprobador, &rbuf_votador, 1, 5};
    task_supervisor_args = (task_supervisor_args_t) {tareas, VOTADOR_MASK};

    // Tabla de tareas vigiladas (lo necesario para reiniciarlas)
    tareas[T_SENSOR]      = (tarea_desc_t) {&task_sensor, TASK_SENSOR, "TASK_SENSOR", TASK_SENSOR_STACK_SIZE, &task_sensor_args, CORE0};
    tareas[T_VOTADOR]     = (tarea_desc_t) {&task_votador, TASK_VOTADOR, "TASK_VOTADOR", TASK_VOTADOR_STACK_SIZE, &task_votador_args, CORE1};
    tareas[T_COMPROBADOR] = (tarea_desc_t) {&task_comprobador, TASK_COMPROBADOR, "TASK_COMPROBADOR", TASK_COMPROBADOR_STACK_SIZE, &task_comprobador_args, CORE1};
    tareas[T_MONITOR]     = (tarea_desc_t) {&task_monitor, TASK_MONITOR, "TASK_MONITOR", TASK_MONITOR_STACK_SIZE, &task_monitor_args, CORE1};
    tareas[T_TELEMETRIA]  = (tarea_desc_t) {&task_telemetria, TASK_TELEMETRIA, "TASK_TELEMETRIA", TASK_TELEMETRIA_STACK_SIZE, NULL, CORE1};

    uint8_t anterior = INIT;
    esp_err_t ret;

    STATE_MACHINE(sys_stf)
    {
        STATE_MACHINE_BEGIN();

        STATE(INIT)
        {
            STATE_BEGIN();
            ESP_LOGI(TAG, "State: INIT");

            ret = nvs_flash_init();
            if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND)
            {
                ESP_ERROR_CHECK(nvs_flash_erase());
                ESP_ERROR_CHECK(nvs_flash_init());
            }

            // Consola por driver de UART para poder recibir órdenes
            if (!uart_is_driver_installed(UART_NUM_0)) {
                ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 256, 0, 0, NULL, 0));
                uart_vfs_dev_use_driver(UART_NUM_0);
            }

            // Telemetría y órdenes primero, para ver todo lo que pasa en el arranque
            telemetria_init();
            arrancar(T_TELEMETRIA);
            system_task_start_in_core(&sys_stf, &task_comandos, TASK_COMANDOS, "TASK_COMANDOS",
                                      TASK_COMANDOS_STACK_SIZE, NULL, 1, CORE0);

            // Parte 1: causa del último reset y test de arranque
            reset_registrar();
            ESP_ERROR_CHECK(checkpoint_init());
            if (!post_ejecutar(VOTADOR_MASK)) {
                estado_solicitar(ERROR, "POST fallido");
                STATE_END();
            }

            // Parte 2/3: recuperación desde el checkpoint (triple copia votada)
            ckpt_recuperacion_t rec = checkpoint_recuperar();

            // Tareas de la P1
            ESP_LOGI(TAG, "starting tasks...");
            arrancar(T_MONITOR);
            arrancar(T_COMPROBADOR);
            arrancar(T_VOTADOR);
            arrancar(T_SENSOR);

            // Supervisor (vigila latidos y hace los KAT)
            system_task_start_in_core(&sys_stf, &task_supervisor, TASK_SUPERVISOR, "TASK_SUPERVISOR",
                                      TASK_SUPERVISOR_STACK_SIZE, &task_supervisor_args, 2, CORE0);
            ESP_LOGI(TAG, "Done");

            if (rec.recuperado) {
                estado_solicitar(RECOVERY_MODE, "reanudacion desde checkpoint");
            } else {
                estado_solicitar(NORMAL_MODE, "arranque en frio");
            }

            STATE_END();
        }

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

            // Parada controlada. El supervisor primero, para que no intente
            // reiniciar las tareas que se están deteniendo.
            parar(&task_supervisor, TASK_SUPERVISOR_TIMEOUT_MS);
            parar(&task_sensor, TASK_SENSOR_TIMEOUT_MS);
            parar(&task_votador, TASK_VOTADOR_TIMEOUT_MS);
            parar(&task_comprobador, TASK_COMPROBADOR_TIMEOUT_MS);
            parar(&task_monitor, TASK_MONITOR_TIMEOUT_MS);

            // La telemetría y las órdenes siguen activas: permiten ver el
            // estado y reiniciar con "!inject reset".
            ESP_LOGE(TAG, "Sensor ERROR. Repare and restart.");

            STATE_END();
        }

        STATE_MACHINE_END();
    }
}
