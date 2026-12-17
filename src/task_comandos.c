/**********************************************************************
* FILENAME : task_comandos.c
*
* DESCRIPTION :
*       Órdenes por el puerto serie para inyectar fallos sin tocar la placa
*       (P2, Parte 3, Apartado VIII). Los tests automáticos (pytest) envían
*       estas órdenes y comprueban la reacción del sistema en el log.
*
*       !inject s1 | s2 | s3          Alterna un fallo en ese sensor (lectura = 0)
*       !inject votador_cuelga        El votador deja de latir (se arregla al reiniciarlo)
*       !inject votador_cuelga_siempre El votador no se recupera al reiniciarlo
*       !inject votador_error         El votador calcula mal (lo detecta el KAT)
*       !inject bitflip               Invierte un bit en el dúplex temporal (1 vez)
*       !inject tlm_corrupta          Corrompe la siguiente trama de telemetría
*       !inject ckpt_corrupto <n>     Daña la copia n (0..2) del checkpoint
*       !inject ckpt_corrupto_mismo   Daña las copias 1 y 2 en el mismo bit
*       !inject ckpt_corte            Corte de alimentación en mitad de un guardado
*       !inject wdt                   Cuelga el supervisor (lo detecta el TWDT)
*       !inject reset                 Reinicio software inmediato
*       !ckpt                         Guarda un checkpoint ahora
*       !borrar_ckpt                  Borra el checkpoint (próximo arranque en frío)
*       !clear                        Quita todos los fallos inyectados
*       !status                       Muestra estado, fallos y muestras
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <esp_log.h>
#include <esp_system.h>
#include <driver/uart.h>
#include <driver/uart_vfs.h>

#include "config.h"
#include "supervision.h"
#include "checkpoint.h"
#include "telemetria.h"
#include "fallos.h"

static const char *TAG = "STF_P2:comandos";

#define CMD_UART      UART_NUM_0
#define CMD_MAX_LINEA 64

static void inyectar(const char *arg)
{
    if (strcmp(arg, "s1") == 0 || strcmp(arg, "s2") == 0 || strcmp(arg, "s3") == 0) {
        int n = arg[1] - '0';
        uint32_t f = (n == 1) ? F_SENSOR1 : (n == 2) ? F_SENSOR2 : F_SENSOR3;
        fallo_conmutar(f);
        ESP_LOGW(TAG, "[CMD] fallo sensor %d %s", n, fallo_activo(f) ? "ACTIVO" : "INACTIVO");
    } else if (strcmp(arg, "votador_cuelga") == 0) {
        fallo_activar(F_VOTADOR_CUELGA);
    } else if (strcmp(arg, "votador_cuelga_siempre") == 0) {
        fallo_activar(F_VOTADOR_CUELGA_SIEMPRE);
    } else if (strcmp(arg, "votador_error") == 0) {
        fallo_activar(F_VOTADOR_ERROR);
    } else if (strcmp(arg, "bitflip") == 0) {
        fallo_activar(F_BITFLIP);
    } else if (strcmp(arg, "tlm_corrupta") == 0) {
        fallo_activar(F_TLM_CORRUPTA);
    } else if (strncmp(arg, "ckpt_corrupto_mismo", 19) == 0) {
        checkpoint_corromper(1, true);
        checkpoint_corromper(2, true);
    } else if (strncmp(arg, "ckpt_corrupto", 13) == 0) {
        int copia = (arg[13] == ' ') ? atoi(&arg[14]) : 1;
        checkpoint_corromper((uint8_t) copia, false);
    } else if (strcmp(arg, "ckpt_corte") == 0) {
        checkpoint_guardar(sistema->sys_state, true);   // no vuelve: reinicia el chip
    } else if (strcmp(arg, "wdt") == 0) {
        fallo_activar(F_SUP_CUELGA);
    } else if (strcmp(arg, "reset") == 0) {
        ESP_LOGW(TAG, "[CMD] reinicio software");
        fflush(stdout);
        vTaskDelay(pdMS_TO_TICKS(50));
        esp_restart();
    } else {
        ESP_LOGW(TAG, "[CMD] fallo desconocido: %s", arg);
        return;
    }
    telemetria_enviar(TLM_EVT, "INJECT,%s", arg);
}

static void ejecutar(char *linea)
{
    ESP_LOGI(TAG, "[CMD] %s", linea);

    if (strncmp(linea, "!inject ", 8) == 0) {
        inyectar(linea + 8);
    } else if (strcmp(linea, "!clear") == 0) {
        fallo_limpiar(F_TODOS);
        ESP_LOGI(TAG, "[CMD] fallos limpiados");
    } else if (strcmp(linea, "!status") == 0) {
        ESP_LOGI(TAG, "[CMD] estado=%s fallos=0x%04lX muestras=%lu",
                 estado_nombre(sistema->sys_state), (unsigned long) fallos_actuales(),
                 (unsigned long) ckpt_n_muestras);
    } else if (strcmp(linea, "!ckpt") == 0) {
        checkpoint_guardar(sistema->sys_state, false);
    } else if (strcmp(linea, "!borrar_ckpt") == 0) {
        checkpoint_borrar();
    } else {
        ESP_LOGW(TAG, "[CMD] orden desconocida");
    }
}

SYSTEM_TASK(TASK_COMANDOS)
{
    TASK_BEGIN();
    ESP_LOGI(TAG, "Task Comandos running");

    // Se instala el driver de UART0 para poder leer órdenes. La consola
    // (printf/ESP_LOG) pasa a escribir a través del driver.
    if (!uart_is_driver_installed(CMD_UART)) {
        ESP_ERROR_CHECK(uart_driver_install(CMD_UART, 256, 0, 0, NULL, 0));
        uart_vfs_dev_use_driver(CMD_UART);
    }

    char linea[CMD_MAX_LINEA];
    size_t n = 0;
    uint8_t c;

    TASK_LOOP()
    {
        if (uart_read_bytes(CMD_UART, &c, 1, pdMS_TO_TICKS(200)) != 1) {
            continue;
        }
        if (c == '\r' || c == '\n') {
            if (n > 0) {
                linea[n] = '\0';
                ejecutar(linea);
                n = 0;
            }
        } else if (n < CMD_MAX_LINEA - 1) {
            linea[n++] = (char) c;
        }
    }

    ESP_LOGI(TAG, "Deteniendo la tarea ...");
    TASK_END();
}
