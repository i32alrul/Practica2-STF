/**********************************************************************
* FILENAME : task_votador.c       
*
* DESCRIPTION : 
* Tarea encargada de procesar las lecturas en binario de los tres termistores
* y obtener un valor resultante por votación mayoritaria bit a bit, que se
* envía al Monitor. Una máscara binaria indica qué bits participan en la
* votación; el resto permanecen a 0 en el resultado.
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

static const char *TAG = "STF_P1:task_votador";

SYSTEM_TASK(TASK_VOTADOR)
{
    TASK_BEGIN();
    ESP_LOGI(TAG,"Task Votador running");

    // Recibe y desempaqueta los argumentos (los dos buffers)
    task_votador_args_t* ptr_args = (task_votador_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf_in = ptr_args->rbuf_in;   // Viene del Sensor
    RingbufHandle_t* rbuf_out = ptr_args->rbuf_out; // Va hacia el Monitor
    // >>> NUEVO (P1-3 paso 5): máscara de bits que participan en la votación
    uint16_t mask = ptr_args->mask;

    size_t length;
    void *ptr_in;
    void *ptr_out;
    sensor_to_votador_msg_t *msg_in;
    monitor_msg_t msg_out;

    // Copias locales de las tres lecturas
    uint16_t a, b, c;

    ESP_LOGI(TAG, "Mascara de votacion: 0x%04X", mask);

    // Loop
    TASK_LOOP()
    {
        // Se bloquea esperando recibir temp1, temp2 y temp3 desde la tarea Sensor
        ptr_in = xRingbufferReceive(*rbuf_in, &length, pdMS_TO_TICKS(1000));

        if (ptr_in != NULL) 
        {
            msg_in = (sensor_to_votador_msg_t *) ptr_in;

            a = msg_in->temp1;
            b = msg_in->temp2;
            c = msg_in->temp3;

            // Libera el espacio del buffer de entrada
            vRingbufferReturnItem(*rbuf_in, ptr_in);

            // >>> MODIFICADO (P1-3 paso 5): votación mayoritaria bit a bit con máscara
            // V = ((a AND b) OR (a AND c) OR (b AND c)) AND mask
            msg_out.source = MSG_FROM_VOTADOR;
            msg_out.payload.lsb_votado = ((a & b) | (a & c) | (b & c)) & mask;
            // >>> FIN MODIFICACIÓN

            // Envía únicamente el valor resultante a la tarea Monitor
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