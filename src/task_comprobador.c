/**********************************************************************
* FILENAME : task_comprobador.c
*
* DESCRIPTION :
*       Diagnóstico de los tres sensores cada N periodos (P1): rango válido y
*       discrepancias por parejas bajo la máscara. La lógica está en
*       tmr_diagnosticar(). P2: latido en cada vuelta, y mientras el sistema
*       está en RECOVERY_MODE el comprobador solo puede llevarlo a ERROR
*       (la salida de RECOVERY la decide el supervisor).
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
#include "checkpoint.h"
#include "telemetria.h"

static const char *TAG = "STF_P2:task_comprobador";

SYSTEM_TASK(TASK_COMPROBADOR)
{
    TASK_BEGIN();
    ESP_LOGI(TAG,"Task Comprobador running");

    task_comprobador_args_t* ptr_args = (task_comprobador_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf_in = ptr_args->rbuf_in;   // Viene del Sensor
    RingbufHandle_t* rbuf_out = ptr_args->rbuf_out; // Va hacia el Monitor
    uint16_t mask = ptr_args->mask;

    size_t length;
    void *ptr_in;
    void *ptr_out;
    sensor_to_comprobador_msg_t *msg_in;
    monitor_msg_t msg_out;
    uint16_t a, b, c;
    char motivo[48];

    TASK_LOOP()
    {
        latido(T_COMPROBADOR);

        ptr_in = xRingbufferReceive(*rbuf_in, &length, pdMS_TO_TICKS(500));
        if (ptr_in == NULL) {
            continue;
        }

        msg_in = (sensor_to_comprobador_msg_t *) ptr_in;
        a = msg_in->temp1;
        b = msg_in->temp2;
        c = msg_in->temp3;
        vRingbufferReturnItem(*rbuf_in, ptr_in);

        tmr_diag_t d = tmr_diagnosticar(a, b, c, mask);

        if (d.defectuoso != ckpt_sensor_defectuoso) {
            telemetria_enviar(TLM_EVT, "DIAG,%u,%u,%u,%u", d.defectuoso, a, b, c);
        }
        ckpt_sensor_defectuoso = d.defectuoso;

        // Se informa al Monitor del diagnóstico
        msg_out.source = MSG_FROM_COMPROBADOR;
        msg_out.payload.sensor_defectuoso = d.defectuoso;
        if (xRingbufferSendAcquire(*rbuf_out, &ptr_out, sizeof(monitor_msg_t), pdMS_TO_TICKS(100)) == pdTRUE)
        {
            memcpy(ptr_out, &msg_out, sizeof(monitor_msg_t));
            xRingbufferSendComplete(*rbuf_out, ptr_out);
        }
        else
        {
            ESP_LOGW(TAG, "Buffer hacia monitor lleno");
        }

        // Cambio de estado (solo si es distinto del actual)
        uint8_t actual = __task->system->sys_state;
        bool permitido = (actual == NORMAL_MODE || actual == DEGRADED_MODE)
                      || (d.nuevo_estado == ERROR && actual != ERROR);
        if (permitido && actual != d.nuevo_estado)
        {
            if (d.nuevo_estado == NORMAL_MODE) {
                snprintf(motivo, sizeof(motivo), "los tres sensores coinciden");
            } else if (d.nuevo_estado == DEGRADED_MODE) {
                snprintf(motivo, sizeof(motivo), "falla el sensor %u", d.defectuoso);
            } else {
                snprintf(motivo, sizeof(motivo), "fallo critico de sensores");
            }
            // En fallo crítico se da tiempo al Monitor a imprimir el aviso
            if (d.nuevo_estado == ERROR) {
                vTaskDelay(pdMS_TO_TICKS(200));
            }
            estado_solicitar(d.nuevo_estado, motivo);
        }
    }

    ESP_LOGI(TAG,"Deteniendo la tarea ...");
    TASK_END();
}
