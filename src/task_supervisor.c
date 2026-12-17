/**********************************************************************
* ARCHIVO : task_supervisor.c
*
* QUÉ HACE :
*       El supervisor: vigila que las demás tareas sigan funcionando y las
*       pone en marcha de nuevo si se cuelgan. Cada medio segundo:
*
*       1) Mira los latidos. Si una tarea lleva 3 s sin latir, se da por
*          colgada ("[SUP] votador:SIN LATIDO"): el sistema pasa a
*          RECOVERY_MODE y la tarea se reinicia. Si tras 3 reinicios sigue
*          sin latir, se da por perdida y el sistema pasa a ERROR.
*       2) Cada 5 s examina al votador con una respuesta conocida (KAT). Esto
*          detecta un votador que sigue vivo (late) pero calcula mal.
*       3) Cuando todas las tareas vuelven a latir y el examen sale bien,
*          devuelve el sistema a NORMAL_MODE.
*
*       ¿Y quién vigila al supervisor? El propio chip: el supervisor se
*       apunta al "watchdog de tareas" (TWDT), un temporizador que hay que
*       poner a cero regularmente. Si el supervisor se cuelga y deja de
*       hacerlo, en 5 s el TWDT reinicia el chip entero.
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <stdio.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <esp_log.h>
#include <esp_timer.h>
#include <esp_task_wdt.h>   // watchdog de tareas (TWDT)

#include "config.h"
#include "supervision.h"
#include "telemetria.h"
#include "fallos.h"

static const char *TAG = "STF_P2:supervisor";

// Reinicia una tarea: la detiene (si está colgada, se elimina igualmente) y
// la vuelve a arrancar con los mismos datos de su ficha.
static void reiniciar_tarea(tarea_desc_t *d, tarea_id_t id)
{
    // Al reiniciar el votador desaparecen sus averías "pasajeras" de prueba
    // (cuelgue y error de cálculo), como pasaría con un fallo transitorio
    // real. La avería "permanente" (F_VOTADOR_CUELGA_SIEMPRE) se mantiene.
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
    tarea_desc_t *tareas = args->tareas;   // fichas de las tareas vigiladas
    uint16_t mask = args->mask;

    // Por cada tarea: cuántas veces se ha reiniciado seguidas y cuándo se
    // reinició por última vez (0 = no está pendiente de volver a latir).
    // Son "static" para no perderse si el supervisor se para y se rearranca.
    static uint8_t reinicios[N_TAREAS_VIGILADAS];
    static int64_t reiniciada_us[N_TAREAS_VIGILADAS];

    bool kat_ok = true;                            // resultado del último examen
    int64_t ultimo_kat_us = esp_timer_get_time();  // cuándo se hizo el último examen
    int64_t recovery_desde_us = 0;                 // cuándo se entró en RECOVERY_MODE

    // El supervisor se apunta al watchdog de tareas del chip.
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));

    TASK_LOOP()
    {
        // Se pone a cero el watchdog: "el supervisor sigue funcionando".
        esp_task_wdt_reset();

        // Avería de prueba: el supervisor se queda atascado en un bucle que
        // no termina nunca y ya no pone a cero el watchdog. En 5 s el
        // watchdog reinicia el chip y, al arrancar, [RST] dirá TASK_WDT.
        if (fallo_activo(F_SUP_CUELGA)) {
            ESP_LOGW(TAG, "[SUP] supervisor colgado (fallo inyectado)");
            fflush(stdout);
            while (1) {
            }
        }

        // Mientras se arranca (INIT) o con el sistema parado (ERROR) no hay
        // nada que vigilar: se espera al siguiente turno.
        uint8_t estado = sistema->sys_state;
        if (estado == ERROR || estado == INIT) {
            vTaskDelay(pdMS_TO_TICKS(SUP_PERIODO_MS));
            continue;
        }

        int64_t ahora = esp_timer_get_time();

        // 1) Revisión de los latidos, tarea por tarea.
        for (int i = 0; i < N_TAREAS_VIGILADAS; i++) {
            int64_t ultimo = latido_ultimo_us[i];

            if (ahora - ultimo > (int64_t) HB_TIMEOUT_MS * 1000) {
                // Lleva demasiado tiempo sin latir: está colgada.
                ESP_LOGW(TAG, "[SUP] %s:SIN LATIDO (%lld ms)", tarea_nombre(i),
                         (long long)((ahora - ultimo) / 1000));
                telemetria_enviar(TLM_EVT, "SIN_LATIDO,%s", tarea_nombre(i));

                // Si ya se ha reiniciado demasiadas veces, se da por perdida.
                if (reinicios[i] >= SUP_MAX_REINICIOS) {
                    ESP_LOGE(TAG, "[SUP] %s:IRRECUPERABLE tras %u reinicios",
                             tarea_nombre(i), reinicios[i]);
                    telemetria_enviar(TLM_EVT, "IRRECUPERABLE,%s", tarea_nombre(i));
                    estado_solicitar(ERROR, "tarea irrecuperable");
                    break;
                }

                // Si no, se pasa a RECOVERY_MODE y se reinicia la tarea.
                estado_solicitar(RECOVERY_MODE, "tarea sin latido");
                reiniciar_tarea(&tareas[i], i);
                reinicios[i]++;
                reiniciada_us[i] = esp_timer_get_time();
                // Se le da un margen completo para volver a latir.
                latido_ultimo_us[i] = reiniciada_us[i];
                ESP_LOGW(TAG, "[SUP] %s:REINICIO %u/%u", tarea_nombre(i),
                         reinicios[i], SUP_MAX_REINICIOS);
            } else if (reiniciada_us[i] != 0 && ultimo > reiniciada_us[i]) {
                // La tarea reiniciada ha vuelto a latir: se ha recuperado.
                ESP_LOGI(TAG, "[SUP] %s:VIVO (%lld ms tras el reinicio)", tarea_nombre(i),
                         (long long)((ultimo - reiniciada_us[i]) / 1000));
                telemetria_enviar(TLM_EVT, "VIVO,%s", tarea_nombre(i));
                reiniciada_us[i] = 0;
                reinicios[i] = 0;
            }
        }

        // 2) Examen del votador, cada KAT_PERIODO_MS.
        if (ahora - ultimo_kat_us >= (int64_t) KAT_PERIODO_MS * 1000) {
            ultimo_kat_us = ahora;
            bool ok = kat_votador(mask);
            if (!ok) {
                // Ha suspendido: calcula mal aunque siga latiendo.
                ESP_LOGE(TAG, "[KAT] votador:FALLO");
                telemetria_enviar(TLM_EVT, "KAT_FALLO,votador");
                estado_solicitar(RECOVERY_MODE, "KAT del votador fallido");
                reiniciar_tarea(&tareas[T_VOTADOR], T_VOTADOR);
                ESP_LOGW(TAG, "[SUP] votador:REINICIO por KAT");
                // El siguiente examen se adelanta (1,5 s en vez de 5 s) para
                // comprobar cuanto antes que el reinicio lo ha arreglado.
                ultimo_kat_us = ahora - (int64_t)(KAT_PERIODO_MS - 1500) * 1000;
            } else if (!kat_ok) {
                // Ha aprobado después de haber suspendido: reparado.
                ESP_LOGI(TAG, "[KAT] votador:OK");
                telemetria_enviar(TLM_EVT, "KAT_OK,votador");
            }
            kat_ok = ok;
        }

        // 3) ¿Se puede salir de RECOVERY_MODE? Solo si todas las tareas han
        //    latido después de entrar en ese estado, ninguna está pendiente de
        //    recuperarse y el último examen del votador salió bien.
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

        // Se espera hasta la siguiente revisión.
        vTaskDelay(pdMS_TO_TICKS(SUP_PERIODO_MS));
    }

    // Al detenerse, el supervisor se borra del watchdog para que este no
    // reinicie el chip por echarlo de menos.
    esp_task_wdt_delete(NULL);
    ESP_LOGI(TAG, "Deteniendo la tarea ...");
    TASK_END();
}
