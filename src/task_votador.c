/**********************************************************************
* FILENAME : task_votador.c
*
* DESCRIPTION :
*       Votación mayoritaria bit a bit de las tres lecturas (P1). La lógica
*       está en tmr_votar() para poder probarla con el KAT del supervisor.
*       P2: latido en cada vuelta e inyección de fallos de cuelgue.
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* AUTHOR :   Dr. Fernando Leon (fernando.leon@uco.es) University of Cordoba
******************************************************************************/

#include <stdio.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>

#include <esp_system.h>
#include <esp_log.h>

#include "config.h"
#include "tmr.h"
#include "supervision.h"
#include "fallos.h"

static const char *TAG = "STF_P2:task_votador";

SYSTEM_TASK(TASK_VOTADOR)
{
    TASK_BEGIN();
    ESP_LOGI(TAG,"Task Votador running");

    task_votador_args_t* ptr_args = (task_votador_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf_in = ptr_args->rbuf_in;   // Viene del Sensor
    RingbufHandle_t* rbuf_out = ptr_args->rbuf_out; // Va hacia el Monitor
    uint16_t mask = ptr_args->mask;

    size_t length;
    void *ptr_in;
    void *ptr_out;
    sensor_to_votador_msg_t *msg_in;
    monitor_msg_t msg_out;
    uint16_t a, b, c;

    ESP_LOGI(TAG, "Mascara de votacion: 0x%04X", mask);

    TASK_LOOP()
    {
        // >>> P2: fallo inyectado. La tarea sigue existiendo pero deja de
        // trabajar y de latir, como si se hubiera quedado bloqueada.
        if (fallo_activo(F_VOTADOR_CUELGA | F_VOTADOR_CUELGA_SIEMPRE)) {
            ESP_LOGW(TAG, "[VOT] votador colgado (fallo inyectado)");
            while (fallo_activo(F_VOTADOR_CUELGA | F_VOTADOR_CUELGA_SIEMPRE)) {
                vTaskDelay(pdMS_TO_TICKS(100));
            }
        }

        latido(T_VOTADOR);

        ptr_in = xRingbufferReceive(*rbuf_in, &length, pdMS_TO_TICKS(500));
        if (ptr_in != NULL)
        {
            msg_in = (sensor_to_votador_msg_t *) ptr_in;
            a = msg_in->temp1;
            b = msg_in->temp2;
            c = msg_in->temp3;
            vRingbufferReturnItem(*rbuf_in, ptr_in);

            // V = ((a AND b) OR (a AND c) OR (b AND c)) AND mask
            msg_out.source = MSG_FROM_VOTADOR;
            msg_out.payload.lsb_votado = tmr_votar(a, b, c, mask);

            if (xRingbufferSendAcquire(*rbuf_out, &ptr_out, sizeof(monitor_msg_t), pdMS_TO_TICKS(100)) == pdTRUE)
            {
                memcpy(ptr_out, &msg_out, sizeof(monitor_msg_t));
                xRingbufferSendComplete(*rbuf_out, ptr_out);
            }
            else
            {
                ESP_LOGW(TAG, "Buffer hacia monitor lleno");
            }
        }
    }

    ESP_LOGI(TAG,"Deteniendo la tarea ...");
    TASK_END();
}
