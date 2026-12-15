/******************************************************************************
* FILENAME : main.c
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

// libc
#include <stdio.h>
#include <assert.h>

// freertos
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/ringbuf.h>
#include <freertos/semphr.h>

// esp-idf
#include <esp_log.h>
#include <esp_event.h>
#include <nvs_flash.h>

// propias
#include "config.h"
#include "system.h"

static const char *TAG = "STF_P1:main";

// Punto de entrada
void app_main(void)
{
    system_t sys_stf_p1;

    ESP_LOGI(TAG,"Starting STF_P1 system");
    system_create(&sys_stf_p1, SYS_NAME);

    // --- NUEVO (Apartado 4): Registro de los nuevos estados de la máquina ---
    system_register_state(&sys_stf_p1, INIT);
    system_register_state(&sys_stf_p1, NORMAL_MODE);
    system_register_state(&sys_stf_p1, DEGRADED_MODE);
    system_register_state(&sys_stf_p1, ERROR);
    system_set_default_state(&sys_stf_p1, INIT);
    // ------------------------------------------------------------------------

    // Define manejadores de tareas
    system_task_t task_sensor;
    system_task_t task_monitor;
    system_task_t task_comprobador;
    system_task_t task_votador;

    // Define y crea los buffers cíclicos
    RingbufHandle_t rbuf_monitor;
    rbuf_monitor = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);

    RingbufHandle_t rbuf_comprobador;
    rbuf_comprobador = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);

    RingbufHandle_t rbuf_votador;
    rbuf_votador = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);

    // variable para códigos de retorno 
    esp_err_t ret;

    // Código de la máquina de estados
    STATE_MACHINE(sys_stf_p1) 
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

            // Inicia la tarea Monitor en el CORE 1
            ESP_LOGI(TAG, "starting monitor task...");
            task_monitor_args_t task_monitor_args = {&rbuf_monitor};
            system_task_start_in_core(&sys_stf_p1, &task_monitor, TASK_MONITOR, "TASK_MONITOR", TASK_MONITOR_STACK_SIZE, &task_monitor_args, 0, CORE1);
            ESP_LOGI(TAG, "Done");

            // Delay
            vTaskDelay(pdMS_TO_TICKS(1000));

            // Inicia la tarea Comprobador en el CORE 1
            ESP_LOGI(TAG, "starting comprobador task...");
            task_comprobador_args_t task_comprobador_args = {&rbuf_comprobador, &rbuf_monitor, VOTADOR_MASK};
            system_task_start_in_core(&sys_stf_p1, &task_comprobador, TASK_COMPROBADOR, "TASK_COMPROBADOR", TASK_COMPROBADOR_STACK_SIZE, &task_comprobador_args, 0, CORE1);
            ESP_LOGI(TAG, "Done");

            // Inicia la tarea Votador en el CORE 1
            ESP_LOGI(TAG, "starting votador task...");
            // >>> MODIFICADO (P1-3 paso 5): se pasa la máscara como tercer argumento
            task_votador_args_t task_votador_args = {&rbuf_votador, &rbuf_monitor, VOTADOR_MASK};
            system_task_start_in_core(&sys_stf_p1, &task_votador, TASK_VOTADOR, "TASK_VOTADOR", TASK_VOTADOR_STACK_SIZE, &task_votador_args, 0, CORE1);
            ESP_LOGI(TAG, "Done");

            // Inicia la tarea Sensor en el CORE 0
            ESP_LOGI(TAG, "starting sensor task...");
            task_sensor_args_t task_sensor_args = {&rbuf_monitor, &rbuf_comprobador, &rbuf_votador, 1, 5};
            system_task_start_in_core(&sys_stf_p1, &task_sensor, TASK_SENSOR, "TASK_SENSOR", TASK_SENSOR_STACK_SIZE, &task_sensor_args, 0, CORE0);
            ESP_LOGI(TAG, "Done");

            // --- NUEVO (Apartado 4): Transición inicial a NORMAL_MODE ---
            SWITCH_ST(&sys_stf_p1, NORMAL_MODE);

            STATE_END();
        }

        // --- NUEVO (Apartado 4): Implementación de los estados operativos ---
        STATE(NORMAL_MODE)
        {
            STATE_BEGIN();
            ESP_LOGI(TAG, "State: NORMAL_MODE");
            STATE_END();
        }

        STATE(DEGRADED_MODE)
        {
            STATE_BEGIN();
            ESP_LOGW(TAG, "State: DEGRADED_MODE");
            STATE_END();
        }

        STATE(ERROR)
        {
            STATE_BEGIN();
            ESP_LOGE(TAG, "State: ERROR");

            // Detenemos de forma controlada las tareas del sistema
            if (system_task_alive(&sys_stf_p1, &task_sensor)) {
                system_task_stop(&sys_stf_p1, &task_sensor, TASK_SENSOR_TIMEOUT_MS);
            }
            if (system_task_alive(&sys_stf_p1, &task_votador)) {
                system_task_stop(&sys_stf_p1, &task_votador, TASK_VOTADOR_TIMEOUT_MS);
            }
            if (system_task_alive(&sys_stf_p1, &task_comprobador)) {
                system_task_stop(&sys_stf_p1, &task_comprobador, TASK_COMPROBADOR_TIMEOUT_MS);
            }
            if (system_task_alive(&sys_stf_p1, &task_monitor)) {
                system_task_stop(&sys_stf_p1, &task_monitor, TASK_MONITOR_TIMEOUT_MS);
            }

            // Mensaje final de fallo crítico en el sensor
            ESP_LOGE(TAG, "Sensor ERROR. Repare and restart.");

            STATE_END();
        }
        // --------------------------------------------------------------------

        STATE_MACHINE_END();
    }
}