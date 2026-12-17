/**********************************************************************
* ARCHIVO : task_monitor.c
*
* QUÉ HACE :
*       Recibe la lectura votada, la convierte en grados y la muestra según
*       el estado del sistema (como en la P1). Novedades de la P2:
*
*       - Dúplex temporal (Parte 2, Apartado IV): cada temperatura se calcula
*         dos veces y se comparan los resultados. Si no coinciden, algo ha
*         fallado en uno de los dos cálculos (por ejemplo, un bit cambiado
*         por una interferencia), y un tercer cálculo decide cuál es el bueno.
*       - Checkpoint (Parte 2, Apartado V): cada 10 medidas guarda una foto
*         del estado en la memoria permanente.
*       - Envía cada medida por telemetría y avisa de que sigue viva (latido).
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
#include <math.h>         // NAN: valor especial "no es un número"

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

// Convierte la lectura en bruto en grados: bruto -> voltios -> ºC.
static float lsb_a_temp(uint16_t lsb)
{
    return _therm_v2t(_therm_lsb2v(lsb));
}

// ¿Son dos resultados exactamente iguales, bit a bit? Se comparan los bits
// en lugar de los números porque eso es justo lo que se quiere detectar:
// cualquier bit cambiado.
static bool mismos_bits(float x, float y)
{
    return memcmp(&x, &y, sizeof(float)) == 0;
}

// Dúplex temporal: el mismo cálculo dos veces, una detrás de otra.
static float temperatura_duplex(uint16_t lsb)
{
    float ta = lsb_a_temp(lsb);   // primer cálculo
    float tb = lsb_a_temp(lsb);   // segundo cálculo

    // Avería de prueba: se cambia un bit del segundo resultado (el bit 22, uno
    // de los que más pesan en la parte decimal) para simular un fallo
    // pasajero. Ocurre una sola vez.
    if (fallo_consumir(F_BITFLIP)) {
        uint32_t bits;
        memcpy(&bits, &tb, sizeof(bits));
        bits ^= (1u << 22);
        memcpy(&tb, &bits, sizeof(bits));
    }

    // Si coinciden, todo bien.
    if (mismos_bits(ta, tb)) {
        return ta;
    }

    // Si no coinciden, un tercer cálculo desempata: gana el resultado que
    // coincida con él (dos contra uno). Si no coincide con ninguno, el
    // resultado es "no es un número" (NAN).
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

    // Datos recibidos al arrancar (ver main.c): su buzón de entrada.
    task_monitor_args_t* ptr_args = (task_monitor_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf = ptr_args->rbuf;

    size_t length;
    void *ptr;
    monitor_msg_t *msg;
    uint8_t sensor_defectuoso = SENSOR_NINGUNO;   // último diagnóstico recibido

    TASK_LOOP()
    {
        // "Sigo viva" para el supervisor.
        latido(T_MONITOR);

        // Se espera un mensaje durante medio segundo como mucho.
        ptr = xRingbufferReceive(*rbuf, &length, pdMS_TO_TICKS(500));
        if (ptr == NULL) {
            continue;
        }
        msg = (monitor_msg_t *) ptr;

        if (msg->source == MSG_FROM_COMPROBADOR)
        {
            // Mensaje del Comprobador: se apunta qué sensor falla.
            sensor_defectuoso = msg->payload.sensor_defectuoso;
            if (sensor_defectuoso == SENSOR_CRITICO) {
                ESP_LOGE(TAG, "=== FALLO CRITICO: discrepancia entre los tres sensores. Sistema detenido ===");
            }
        }
        else if (msg->source == MSG_FROM_VOTADOR)
        {
            // Mensaje del Votador: una lectura nueva.
            uint16_t lsb = msg->payload.lsb_votado;
            float t = temperatura_duplex(lsb);
            uint8_t estado = __task->system->sys_state;

            // Se actualiza el estado en vivo que guarda el checkpoint.
            ckpt_n_muestras++;
            ckpt_ultimo_lsb = lsb;
            uint32_t n = ckpt_n_muestras;

            // Se muestra la medida según el estado del sistema.
            switch (estado)
            {
                case NORMAL_MODE:
                    ESP_LOGI(TAG, "NORMAL_MODE: LSB = %u | T = %.2f C | n = %lu", lsb, t, (unsigned long) n);
                    break;

                case DEGRADED_MODE:
                    // Si todavía no ha llegado el diagnóstico del Comprobador,
                    // no se sabe qué sensor avisar: se espera al siguiente.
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

            // La medida también va a la telemetría.
            telemetria_enviar(TLM_MED, "%u,%.2f,%lu,%s", lsb, t, (unsigned long) n,
                              estado_nombre(estado));

            // Cada CKPT_CADA_N medidas se guarda el checkpoint. En ERROR no,
            // porque el estado ya no es de fiar.
            if (n % CKPT_CADA_N == 0 && estado != ERROR) {
                checkpoint_guardar(estado, false);
            }
        }

        // Se libera el hueco del mensaje en el buzón.
        vRingbufferReturnItem(*rbuf, ptr);
    }

    ESP_LOGI(TAG,"Deteniendo la tarea ...");
    TASK_END();
}
