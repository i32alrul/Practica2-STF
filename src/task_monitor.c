/**********************************************************************
* FILENAME : task_monitor.c
*
* DESCRIPTION :
*       Muestra la temperatura votada según el estado (P1). P2:
*       - Dúplex temporal (Parte 2, Apartado IV): cada temperatura se calcula
*         dos veces y se comparan; si difieren, un tercer cálculo decide.
*       - Checkpoint cada CKPT_CADA_N muestras (Parte 2, Apartado V).
*       - Telemetría MED de cada medida y latido para el supervisor.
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
#include <math.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <esp_system.h>
#include <esp_log.h>

#include "config.h"
#include "therm.h"
#include "supervision.h"
#include "checkpoint.h"
#include "telemetria.h"
#include "fallos.h"

static const char *TAG = "STF_P2:task_monitor";

static float lsb_a_temp(uint16_t lsb)
{
    return _therm_v2t(_therm_lsb2v(lsb));
}

static bool mismos_bits(float x, float y)
{
    return memcmp(&x, &y, sizeof(float)) == 0;
}

// Dúplex temporal: el mismo cálculo dos veces. Un fallo transitorio (por
// ejemplo, un bit invertido en un registro) hace que no coincidan.
static float temperatura_duplex(uint16_t lsb)
{
    float ta = lsb_a_temp(lsb);
    float tb = lsb_a_temp(lsb);

    if (fallo_consumir(F_BITFLIP)) {
        uint32_t bits;
        memcpy(&bits, &tb, sizeof(bits));
        bits ^= (1u << 22);          // bit alto de la mantisa
        memcpy(&tb, &bits, sizeof(bits));
    }

    if (mismos_bits(ta, tb)) {
        return ta;
    }

    // Discrepancia: un tercer cálculo desempata (2 de 3)
    float tc = lsb_a_temp(lsb);
    float t = mismos_bits(tc, ta) ? ta : (mismos_bits(tc, tb) ? tb : NAN);
    ESP_LOGW(TAG, "[DUP] discrepancia %.2f != %.2f, tercer calculo %.2f -> T = %.2f",
             ta, tb, tc, t);
    telemetria_enviar(TLM_EVT, "DUPLEX,%.2f,%.2f,%.2f", ta, tb, t);
    return t;
}

SYSTEM_TASK(TASK_MONITOR)
{
    TASK_BEGIN();
    ESP_LOGI(TAG,"Task Monitor running");

    task_monitor_args_t* ptr_args = (task_monitor_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf = ptr_args->rbuf;

    size_t length;
    void *ptr;
    monitor_msg_t *msg;
    uint8_t sensor_defectuoso = SENSOR_NINGUNO;

    TASK_LOOP()
    {
        latido(T_MONITOR);

        ptr = xRingbufferReceive(*rbuf, &length, pdMS_TO_TICKS(500));
        if (ptr == NULL) {
            continue;
        }
        msg = (monitor_msg_t *) ptr;

        if (msg->source == MSG_FROM_COMPROBADOR)
        {
            sensor_defectuoso = msg->payload.sensor_defectuoso;
            if (sensor_defectuoso == SENSOR_CRITICO) {
                ESP_LOGE(TAG, "=== FALLO CRITICO: discrepancia entre los tres sensores. Sistema detenido ===");
            }
        }
        else if (msg->source == MSG_FROM_VOTADOR)
        {
            uint16_t lsb = msg->payload.lsb_votado;
            float t = temperatura_duplex(lsb);
            uint8_t estado = __task->system->sys_state;

            // Estado vivo para el checkpoint
            ckpt_n_muestras++;
            ckpt_ultimo_lsb = lsb;
            uint32_t n = ckpt_n_muestras;

            switch (estado)
            {
                case NORMAL_MODE:
                    ESP_LOGI(TAG, "NORMAL_MODE: LSB = %u | T = %.2f C | n = %lu", lsb, t, (unsigned long) n);
                    break;

                case DEGRADED_MODE:
                    // Si todavía no ha llegado el diagnóstico del Comprobador, se espera
                    if (sensor_defectuoso == SENSOR_NINGUNO || sensor_defectuoso == SENSOR_CRITICO) {
                        break;
                    }
                    ESP_LOGW(TAG, "DEGRADED_MODE: LSB = %u | T = %.2f C | n = %lu", lsb, t, (unsigned long) n);
                    ESP_LOGW(TAG, "AVISO: sustituir el sensor %u", sensor_defectuoso);
                    break;

                case RECOVERY_MODE:
                    ESP_LOGW(TAG, "RECOVERY_MODE: LSB = %u | T = %.2f C | n = %lu", lsb, t, (unsigned long) n);
                    break;

                default:
                    break;
            }

            telemetria_enviar(TLM_MED, "%u,%.2f,%lu,%s", lsb, t, (unsigned long) n,
                              estado_nombre(estado));

            // Checkpoint periódico (no en ERROR: el estado ya no es fiable)
            if (n % CKPT_CADA_N == 0 && estado != ERROR) {
                checkpoint_guardar(estado, false);
            }
        }

        vRingbufferReturnItem(*rbuf, ptr);
    }

    ESP_LOGI(TAG,"Deteniendo la tarea ...");
    TASK_END();
}
