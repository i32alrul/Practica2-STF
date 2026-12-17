/**********************************************************************
* FILENAME : task_supervisor.c
*
* DESCRIPTION :
*       Supervisor de tareas (P2).
*
*       - Parte 1: vigila los latidos de las tareas. Si una tarea no late en
*         HB_TIMEOUT_MS la da por colgada ("[SUP] votador:SIN LATIDO").
*         Él mismo está suscrito al watchdog de tareas del sistema (TWDT):
*         si se cuelga, el TWDT reinicia el chip.
*       - Parte 2: recuperación. Pasa a RECOVERY_MODE, reinicia la tarea
*         colgada y, cuando todas laten y los tests pasan, vuelve a
*         NORMAL_MODE. Tras SUP_MAX_REINICIOS intentos fallidos, ERROR.
*       - Test de respuesta conocida (KAT) del votador cada KAT_PERIODO_MS:
*         detecta un votador vivo que calcula mal.
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <stdio.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <esp_log.h>
#include <esp_timer.h>
#include <esp_task_wdt.h>

#include "config.h"
#include "supervision.h"
#include "telemetria.h"
#include "fallos.h"

static const char *TAG = "STF_P2:supervisor";

static void reiniciar_tarea(tarea_desc_t *d, tarea_id_t id)
{
    // Un reinicio borra el estado interno de la tarea: los fallos
    // transitorios del votador desaparecen; el permanente no.
    if (id == T_VOTADOR) {
        fallo_limpiar(F_VOTADOR_CUELGA | F_VOTADOR_ERROR);
    }
    system_task_stop(sistema, d->task, 200);
    system_task_start_in_core(sistema, d->task, d->fn, d->nombre, d->stack, d->args, 0, d->core);
}

SYSTEM_TASK(TASK_SUPERVISOR)
{
    TASK_BEGIN();
    ESP_LOGI(TAG, "Task Supervisor running");

    task_supervisor_args_t *args = (task_supervisor_args_t *) TASK_ARGS;
    tarea_desc_t *tareas = args->tareas;
    uint16_t mask = args->mask;

    // Contadores estáticos: sobreviven a una parada y nuevo arranque de la tarea
    static uint8_t reinicios[N_TAREAS_VIGILADAS];
    static int64_t reiniciada_us[N_TAREAS_VIGILADAS];

    bool kat_ok = true;
    int64_t ultimo_kat_us = esp_timer_get_time();
    int64_t recovery_desde_us = 0;

    // Parte 1: el supervisor se vigila con el watchdog de tareas del sistema
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));

    TASK_LOOP()
    {
        esp_task_wdt_reset();

        // Fallo inyectado: bucle infinito sin ceder la CPU. El TWDT lo detecta
        // y reinicia el chip; tras el arranque, [RST] mostrará la causa.
        if (fallo_activo(F_SUP_CUELGA)) {
            ESP_LOGW(TAG, "[SUP] supervisor colgado (fallo inyectado)");
            fflush(stdout);
            while (1) {
            }
        }

        uint8_t estado = sistema->sys_state;
        if (estado == ERROR || estado == INIT) {
            vTaskDelay(pdMS_TO_TICKS(SUP_PERIODO_MS));
            continue;
        }

        int64_t ahora = esp_timer_get_time();

        // 1) Latidos
        for (int i = 0; i < N_TAREAS_VIGILADAS; i++) {
            int64_t ultimo = latido_ultimo_us[i];

            if (ahora - ultimo > (int64_t) HB_TIMEOUT_MS * 1000) {
                ESP_LOGW(TAG, "[SUP] %s:SIN LATIDO (%lld ms)", tarea_nombre(i),
                         (long long)((ahora - ultimo) / 1000));
                telemetria_enviar(TLM_EVT, "SIN_LATIDO,%s", tarea_nombre(i));

                if (reinicios[i] >= SUP_MAX_REINICIOS) {
                    ESP_LOGE(TAG, "[SUP] %s:IRRECUPERABLE tras %u reinicios",
                             tarea_nombre(i), reinicios[i]);
                    telemetria_enviar(TLM_EVT, "IRRECUPERABLE,%s", tarea_nombre(i));
                    estado_solicitar(ERROR, "tarea irrecuperable");
                    break;
                }

                estado_solicitar(RECOVERY_MODE, "tarea sin latido");
                reiniciar_tarea(&tareas[i], i);
                reinicios[i]++;
                reiniciada_us[i] = esp_timer_get_time();
                latido_ultimo_us[i] = reiniciada_us[i];
                ESP_LOGW(TAG, "[SUP] %s:REINICIO %u/%u", tarea_nombre(i),
                         reinicios[i], SUP_MAX_REINICIOS);
            } else if (reiniciada_us[i] != 0 && ultimo > reiniciada_us[i]) {
                // La tarea reiniciada ha vuelto a latir
                ESP_LOGI(TAG, "[SUP] %s:VIVO (%lld ms tras el reinicio)", tarea_nombre(i),
                         (long long)((ultimo - reiniciada_us[i]) / 1000));
                telemetria_enviar(TLM_EVT, "VIVO,%s", tarea_nombre(i));
                reiniciada_us[i] = 0;
                reinicios[i] = 0;
            }
        }

        // 2) Test de respuesta conocida del votador
        if (ahora - ultimo_kat_us >= (int64_t) KAT_PERIODO_MS * 1000) {
            ultimo_kat_us = ahora;
            bool ok = kat_votador(mask);
            if (!ok) {
                ESP_LOGE(TAG, "[KAT] votador:FALLO");
                telemetria_enviar(TLM_EVT, "KAT_FALLO,votador");
                estado_solicitar(RECOVERY_MODE, "KAT del votador fallido");
                reiniciar_tarea(&tareas[T_VOTADOR], T_VOTADOR);
                ESP_LOGW(TAG, "[SUP] votador:REINICIO por KAT");
                // Se adelanta el siguiente KAT para comprobar la reparación
                ultimo_kat_us = ahora - (int64_t)(KAT_PERIODO_MS - 1500) * 1000;
            } else if (!kat_ok) {
                ESP_LOGI(TAG, "[KAT] votador:OK");
                telemetria_enviar(TLM_EVT, "KAT_OK,votador");
            }
            kat_ok = ok;
        }

        // 3) Fin de la recuperación: todas las tareas han latido desde que se
        //    entró en RECOVERY_MODE, ninguna está pendiente y el KAT pasa.
        estado = sistema->sys_state;
        if (estado == RECOVERY_MODE) {
            if (recovery_desde_us == 0) {
                recovery_desde_us = ahora;
            }
            bool todas = kat_ok;
            for (int i = 0; i < N_TAREAS_VIGILADAS; i++) {
                if (reiniciada_us[i] != 0 || latido_ultimo_us[i] <= recovery_desde_us) {
                    todas = false;
                }
            }
            if (todas) {
                estado_solicitar(NORMAL_MODE, "recuperacion completada");
                recovery_desde_us = 0;
            }
        } else {
            recovery_desde_us = 0;
        }

        vTaskDelay(pdMS_TO_TICKS(SUP_PERIODO_MS));
    }

    esp_task_wdt_delete(NULL);
    ESP_LOGI(TAG, "Deteniendo la tarea ...");
    TASK_END();
}
