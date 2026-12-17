/**********************************************************************
* ARCHIVO : task_comprobador.c
*
* QUÉ HACE :
*       Cada N medidas recibe las tres lecturas y decide si algún sensor
*       falla: mira si cada lectura está en un rango razonable y compara los
*       sensores de dos en dos (las cuentas están en tmr_diagnosticar(), en
*       tmr.c). Según el resultado, pide pasar a NORMAL_MODE, DEGRADED_MODE
*       o ERROR, y le cuenta el diagnóstico al Monitor.
*
*       Novedades de la P2: avisa de que sigue viva (latido) y respeta el
*       estado RECOVERY_MODE: mientras el sistema se está recuperando, el
*       comprobador solo puede llevarlo a ERROR. Decidir que la recuperación
*       ha terminado le corresponde al supervisor.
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
#include "checkpoint.h"
#include "telemetria.h"

static const char *TAG = "STF_P2:task_comprobador";

SYSTEM_TASK(TASK_COMPROBADOR)
{
    TASK_BEGIN();
    ESP_LOGI(TAG,"Task Comprobador running");

    // Datos recibidos al arrancar (ver main.c).
    task_comprobador_args_t* ptr_args = (task_comprobador_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf_in = ptr_args->rbuf_in;   // buzón de entrada (le escribe el Sensor)
    RingbufHandle_t* rbuf_out = ptr_args->rbuf_out; // buzón de salida (el del Monitor)
    uint16_t mask = ptr_args->mask;                 // bits que se comparan

    size_t length;
    void *ptr_in;
    void *ptr_out;
    sensor_to_comprobador_msg_t *msg_in;
    monitor_msg_t msg_out;
    uint16_t a, b, c;          // las tres lecturas
    char motivo[48];           // texto del motivo del cambio de estado

    TASK_LOOP()
    {
        // "Sigo viva" para el supervisor.
        latido(T_COMPROBADOR);

        // Se espera un mensaje del Sensor durante medio segundo como mucho.
        // Si no llega, se vuelve al principio del bucle (y se late otra vez).
        ptr_in = xRingbufferReceive(*rbuf_in, &length, pdMS_TO_TICKS(500));
        if (ptr_in == NULL) {
            continue;
        }

        // Se copian las tres lecturas y se libera el hueco del buzón.
        msg_in = (sensor_to_comprobador_msg_t *) ptr_in;
        a = msg_in->temp1;
        b = msg_in->temp2;
        c = msg_in->temp3;
        vRingbufferReturnItem(*rbuf_in, ptr_in);

        // Diagnóstico: qué sensor falla y a qué estado hay que pasar.
        tmr_diag_t d = tmr_diagnosticar(a, b, c, mask);

        // Si el diagnóstico ha cambiado, se avisa por telemetría con las lecturas.
        if (d.defectuoso != ckpt_sensor_defectuoso) {
            telemetria_enviar(TLM_EVT, "DIAG,%u,%u,%u,%u", d.defectuoso, a, b, c);
        }
        // Se apunta para el checkpoint.
        ckpt_sensor_defectuoso = d.defectuoso;

        // Se informa al Monitor del diagnóstico.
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

        // ¿Se puede pedir el cambio de estado? Solo si el sistema está en
        // NORMAL o DEGRADED, o si lo que se pide es ERROR (un fallo grave
        // manda siempre, salvo que ya se esté en ERROR).
        uint8_t actual = __task->system->sys_state;
        bool permitido = (actual == NORMAL_MODE || actual == DEGRADED_MODE)
                      || (d.nuevo_estado == ERROR && actual != ERROR);
        if (permitido && actual != d.nuevo_estado)
        {
            // Se redacta el motivo para el registro.
            if (d.nuevo_estado == NORMAL_MODE) {
                snprintf(motivo, sizeof(motivo), "los tres sensores coinciden");
            } else if (d.nuevo_estado == DEGRADED_MODE) {
                snprintf(motivo, sizeof(motivo), "falla el sensor %u", d.defectuoso);
            } else {
                snprintf(motivo, sizeof(motivo), "fallo critico de sensores");
            }
            // Antes de pasar a ERROR se esperan 200 ms para que el Monitor
            // tenga tiempo de escribir el aviso de fallo crítico.
            if (d.nuevo_estado == ERROR) {
                vTaskDelay(pdMS_TO_TICKS(200));
            }
            estado_solicitar(d.nuevo_estado, motivo);
        }
    }

    ESP_LOGI(TAG,"Deteniendo la tarea ...");
    TASK_END();
}
