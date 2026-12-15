/**********************************************************************
* FILENAME : task_monitor.c       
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
#include <time.h>
#include <stdio.h>
#include <sys/time.h>
#include <math.h>

// freertos
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// esp
#include <esp_system.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_timer.h>

// propias
#include "config.h"
#include "therm.h"

static const char *TAG = "STF_P1:task_monitor";

// Tarea MONITOR
SYSTEM_TASK(TASK_MONITOR)
{
    TASK_BEGIN();
    ESP_LOGI(TAG,"Task Monitor running");

    // Recibe los argumentos de configuración de la tarea y los desempaqueta
    task_monitor_args_t* ptr_args = (task_monitor_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf = ptr_args->rbuf; 

    // variables para reutilizar en el bucle
    size_t length;
    void *ptr;
    monitor_msg_t *msg; 

    // >>> MODIFICADO (P1-3 paso 6): se almacena el último sensor defectuoso entre activaciones
    // >>> ELIMINADO: float ultima_desviacion
    uint8_t sensor_defectuoso = SENSOR_NINGUNO;

    // Loop
    TASK_LOOP()
    {
        // Se bloquea en espera de que haya algo que leer en RingBuffer.
        ptr = xRingbufferReceive(*rbuf, &length, pdMS_TO_TICKS(1000));

        // Si el timeout expira, este puntero es NULL
        if (ptr != NULL) 
        {
            msg = (monitor_msg_t *) ptr;

            if (msg->source == MSG_FROM_COMPROBADOR) 
            {
                // >>> MODIFICADO (P1-3 paso 6): se guarda el diagnóstico del Comprobador
                sensor_defectuoso = msg->payload.sensor_defectuoso;

                if (sensor_defectuoso == SENSOR_CRITICO) {
                    ESP_LOGE(TAG, "=== FALLO CRITICO: discrepancia entre los tres sensores. Sistema detenido ===");
                }
                // >>> FIN MODIFICACIÓN
            }
            else if (msg->source == MSG_FROM_VOTADOR) 
            {
                uint16_t lsb = msg->payload.lsb_votado;
                float v = _therm_lsb2v(lsb);
                float t = _therm_v2t(v);

                // >>> NUEVO (P1-3 paso 6): comportamiento según el estado de la máquina
                switch (__task->system->sys_state)
                {
                    case NORMAL_MODE:
                        ESP_LOGI(TAG, "NORMAL_MODE: LSB = %u | T = %.2f ºC", lsb, t);
                        break;

                    case DEGRADED_MODE:
                        // >>> CORRECCIÓN: si todavía no ha llegado el diagnóstico del
                        // Comprobador (llega por otro camino que el cambio de estado), se espera
                        if (sensor_defectuoso == SENSOR_NINGUNO) {
                            break;
                        }
                        ESP_LOGW(TAG, "DEGRADED_MODE: LSB = %u | T = %.2f ºC", lsb, t);
                        ESP_LOGW(TAG, "AVISO: sustituir el sensor %u", sensor_defectuoso);
                        break;

                    case ERROR:
                        // No se imprime temperatura: el sistema está detenido
                        break;

                    default:
                        // Puede ocurrir al entrar la primera vez desde INIT,
                        // ya que antes de transitar a NORMAL_MODE se crea la tarea Monitor
                        vTaskDelay(100);
                }
                // >>> FIN MODIFICACIÓN
            }

            vRingbufferReturnItem(*rbuf, ptr);
        } 
        else 
        {
            ESP_LOGW(TAG, "Esperando datos ...");
        }
    }
    
    ESP_LOGI(TAG,"Deteniendo la tarea ...");
    TASK_END();
}