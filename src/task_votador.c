/**********************************************************************
* ARCHIVO : task_votador.c
*
* QUÉ HACE :
*       Recibe las tres lecturas del Sensor, las combina en una sola por
*       mayoría (si un sensor dice algo distinto, pierde la votación) y envía
*       el resultado al Monitor. Las cuentas están en tmr_votar() (tmr.c).
*
*       Novedades de la P2: avisa de que sigue viva (latido) y puede simular
*       que se queda colgada, para comprobar que el supervisor lo detecta.
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* AUTOR :    Dr. Fernando Leon (fernando.leon@uco.es) University of Cordoba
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

    // Datos recibidos al arrancar (ver main.c).
    task_votador_args_t* ptr_args = (task_votador_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf_in = ptr_args->rbuf_in;   // buzón de entrada (le escribe el Sensor)
    RingbufHandle_t* rbuf_out = ptr_args->rbuf_out; // buzón de salida (el del Monitor)
    uint16_t mask = ptr_args->mask;                 // bits que se votan

    size_t length;
    void *ptr_in;                    // mensaje recibido
    void *ptr_out;                   // hueco reservado en el buzón de salida
    sensor_to_votador_msg_t *msg_in;
    monitor_msg_t msg_out;
    uint16_t a, b, c;                // las tres lecturas

    ESP_LOGI(TAG, "Mascara de votacion: 0x%04X", mask);

    TASK_LOOP()
    {
        // Avería de prueba: la tarea sigue existiendo pero deja de trabajar
        // y de latir, como si se hubiera quedado bloqueada. Se queda aquí
        // dando vueltas mientras el interruptor siga encendido.
        if (fallo_activo(F_VOTADOR_CUELGA | F_VOTADOR_CUELGA_SIEMPRE)) {
            ESP_LOGW(TAG, "[VOT] votador colgado (fallo inyectado)");
            while (fallo_activo(F_VOTADOR_CUELGA | F_VOTADOR_CUELGA_SIEMPRE)) {
                vTaskDelay(pdMS_TO_TICKS(100));
            }
        }

        // "Sigo viva" para el supervisor.
        latido(T_VOTADOR);

        // Se espera un mensaje del Sensor durante medio segundo como mucho.
        ptr_in = xRingbufferReceive(*rbuf_in, &length, pdMS_TO_TICKS(500));
        if (ptr_in != NULL)
        {
            // Se copian las tres lecturas y se libera el hueco del buzón.
            msg_in = (sensor_to_votador_msg_t *) ptr_in;
            a = msg_in->temp1;
            b = msg_in->temp2;
            c = msg_in->temp3;
            vRingbufferReturnItem(*rbuf_in, ptr_in);

            // Votación: V = ((a AND b) OR (a AND c) OR (b AND c)) AND máscara
            msg_out.source = MSG_FROM_VOTADOR;
            msg_out.payload.lsb_votado = tmr_votar(a, b, c, mask);

            // Se envía el resultado al Monitor.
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
