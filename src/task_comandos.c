/**********************************************************************
* ARCHIVO : task_comandos.c
*
* QUÉ HACE :
*       Lee órdenes escritas por el cable USB (en el Monitor serie, o
*       enviadas por los tests automáticos) para provocar fallos a propósito
*       sin tocar la placa (Parte 3, Apartado VIII). Después se mira en el
*       registro si el sistema ha reaccionado como debía.
*
*       Órdenes disponibles (se escriben y se pulsa Intro):
*
*       !inject s1 | s2 | s3           Enciende o apaga un fallo en ese sensor (lee 0)
*       !inject votador_cuelga         El votador se para (se arregla al reiniciarlo)
*       !inject votador_cuelga_siempre El votador se para y no se arregla al reiniciarlo
*       !inject votador_error          El votador calcula mal (lo detecta el examen KAT)
*       !inject bitflip                Cambia un bit en un cálculo de temperatura (una vez)
*       !inject tlm_corrupta           Estropea la siguiente trama de telemetría
*       !inject ckpt_corrupto <n>      Estropea la copia n (0, 1 o 2) del checkpoint
*       !inject ckpt_corrupto_mismo    Estropea las copias 1 y 2 en el mismo bit
*       !inject ckpt_corte             Simula un corte de luz a mitad de un guardado
*       !inject wdt                    Atasca al supervisor (lo detecta el watchdog)
*       !inject reset                  Reinicia el chip
*       !ckpt                          Guarda un checkpoint ahora
*       !borrar_ckpt                   Borra el checkpoint (el próximo arranque empieza de cero)
*       !clear                         Apaga todos los fallos
*       !status                        Muestra el estado, los fallos y las medidas
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <stdio.h>
#include <stdlib.h>       // atoi(): convertir texto en número
#include <string.h>       // strcmp(): comparar textos

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <esp_log.h>
#include <esp_system.h>
#include <driver/uart.h>      // el puerto serie (UART), que va por el cable USB
#include <driver/uart_vfs.h>

#include "config.h"
#include "supervision.h"
#include "checkpoint.h"
#include "telemetria.h"
#include "fallos.h"

static const char *TAG = "STF_P2:comandos";

#define CMD_UART      UART_NUM_0   // puerto serie 0: el del cable USB
#define CMD_MAX_LINEA 64           // longitud máxima de una orden

// Ejecuta una orden "!inject <algo>". "arg" es lo que va detrás de "!inject ".
static void inyectar(const char *arg)
{
    // strcmp(a, b) == 0 significa "a y b son el mismo texto".
    if (strcmp(arg, "s1") == 0 || strcmp(arg, "s2") == 0 || strcmp(arg, "s3") == 0) {
        int n = arg[1] - '0';   // la cifra del sensor ('1' -> 1)
        uint32_t f = (n == 1) ? F_SENSOR1 : (n == 2) ? F_SENSOR2 : F_SENSOR3;
        fallo_conmutar(f);      // si estaba encendido se apaga, y al revés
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
        // Se mira antes que "ckpt_corrupto" porque empieza igual.
        checkpoint_corromper(1, true);
        checkpoint_corromper(2, true);
    } else if (strncmp(arg, "ckpt_corrupto", 13) == 0) {
        // El número de copia va detrás de un espacio; si no se indica, la 1.
        int copia = (arg[13] == ' ') ? atoi(&arg[14]) : 1;
        checkpoint_corromper((uint8_t) copia, false);
    } else if (strcmp(arg, "ckpt_corte") == 0) {
        checkpoint_guardar(sistema->sys_state, true);   // no vuelve: reinicia el chip
    } else if (strcmp(arg, "wdt") == 0) {
        fallo_activar(F_SUP_CUELGA);
    } else if (strcmp(arg, "reset") == 0) {
        ESP_LOGW(TAG, "[CMD] reinicio software");
        fflush(stdout);                    // se termina de escribir el mensaje
        vTaskDelay(pdMS_TO_TICKS(50));     // y se le da tiempo a salir por el cable
        esp_restart();
    } else {
        ESP_LOGW(TAG, "[CMD] fallo desconocido: %s", arg);
        return;
    }
    // Se deja constancia en la telemetría de qué fallo se ha provocado.
    telemetria_enviar(TLM_EVT, "INJECT,%s", arg);
}

// Ejecuta una línea completa recibida por el cable.
static void ejecutar(char *linea)
{
    // Primero se repite la orden en el registro, para saber qué se pidió.
    ESP_LOGI(TAG, "[CMD] %s", linea);

    if (strncmp(linea, "!inject ", 8) == 0) {
        inyectar(linea + 8);               // lo que va después de "!inject "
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

    // Para poder LEER del cable hace falta instalar el controlador del puerto
    // serie (por defecto el ESP32 solo escribe). Normalmente ya lo ha
    // instalado main.c; esto es por si acaso.
    if (!uart_is_driver_installed(CMD_UART)) {
        ESP_ERROR_CHECK(uart_driver_install(CMD_UART, 256, 0, 0, NULL, 0));
        uart_vfs_dev_use_driver(CMD_UART);
    }

    char linea[CMD_MAX_LINEA];   // la orden que se está recibiendo
    size_t n = 0;                // cuántas letras lleva
    uint8_t c;                   // la última letra recibida

    TASK_LOOP()
    {
        // Se espera una letra durante 200 ms como mucho. Si no llega ninguna,
        // se vuelve al principio del bucle (así la tarea puede pararse si se
        // le pide).
        if (uart_read_bytes(CMD_UART, &c, 1, pdMS_TO_TICKS(200)) != 1) {
            continue;
        }
        if (c == '\r' || c == '\n') {
            // Fin de línea (Intro): si hay una orden escrita, se ejecuta.
            if (n > 0) {
                linea[n] = '\0';
                ejecutar(linea);
                n = 0;
            }
        } else if (n < CMD_MAX_LINEA - 1) {
            // Cualquier otra letra se añade a la orden (si cabe).
            linea[n++] = (char) c;
        }
    }

    ESP_LOGI(TAG, "Deteniendo la tarea ...");
    TASK_END();
}
