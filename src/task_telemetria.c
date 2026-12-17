/**********************************************************************
* FILENAME : task_telemetria.c
*
* DESCRIPTION :
*       Tarea de telemetría (P2, Parte 1, Apartado III). Recibe mensajes del
*       resto de tareas por un buffer cíclico, los empaqueta en tramas de
*       texto con número de secuencia y CRC16 y los escribe en el puerto serie.
*       Además emite un latido (LAT) cada segundo para que el receptor pueda
*       detectar que el sistema ha muerto.
*
*       Formato:  $TLM,<seq>,<tipo>,<datos>*<CRC16 en hex>
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>

#include <esp_log.h>
#include <esp_timer.h>

#include "config.h"
#include "telemetria.h"
#include "supervision.h"
#include "checkpoint.h"
#include "fallos.h"
#include "tmr.h"

static const char *TAG = "STF_P2:telemetria";

typedef struct {
    tlm_tipo_t tipo;
    char datos[TLM_MAX_DATOS];
} tlm_msg_t;

static RingbufHandle_t rbuf_tlm = NULL;

static const char *tipo_texto(tlm_tipo_t t)
{
    switch (t) {
        case TLM_MED: return "MED";
        case TLM_EST: return "EST";
        case TLM_EVT: return "EVT";
        case TLM_LAT: return "LAT";
        default:      return "???";
    }
}

void telemetria_init(void)
{
    if (rbuf_tlm == NULL) {
        rbuf_tlm = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);
    }
}

void telemetria_enviar(tlm_tipo_t tipo, const char *fmt, ...)
{
    if (rbuf_tlm == NULL) {
        return;
    }

    tlm_msg_t msg;
    msg.tipo = tipo;

    va_list args;
    va_start(args, fmt);
    vsnprintf(msg.datos, sizeof(msg.datos), fmt, args);
    va_end(args);

    // Si el buffer está lleno se descarta la trama: la telemetría es secundaria
    // y nunca debe bloquear a la tarea que la genera.
    if (xRingbufferSend(rbuf_tlm, &msg, sizeof(msg), pdMS_TO_TICKS(10)) != pdTRUE) {
        ESP_LOGW(TAG, "Buffer de telemetria lleno, trama descartada");
    }
}

static void emitir(uint32_t seq, const tlm_msg_t *msg)
{
    char cuerpo[TLM_MAX_DATOS + 24];
    int n = snprintf(cuerpo, sizeof(cuerpo), "TLM,%lu,%s,%s",
                     (unsigned long) seq, tipo_texto(msg->tipo), msg->datos);
    if (n < 0) {
        return;
    }
    if (n >= (int) sizeof(cuerpo)) {
        n = sizeof(cuerpo) - 1;
    }

    uint16_t crc = crc16_ccitt(cuerpo, n);

    // Fallo inyectado: se altera un carácter DESPUÉS de calcular el CRC, como
    // si el canal hubiera corrompido un byte. El receptor debe detectarlo.
    if (fallo_consumir(F_TLM_CORRUPTA)) {
        cuerpo[n - 1] ^= 0x01;
        ESP_LOGW(TAG, "[TLM] trama %lu corrompida a proposito", (unsigned long) seq);
    }

    printf("$%s*%04X\n", cuerpo, crc);
}

SYSTEM_TASK(TASK_TELEMETRIA)
{
    TASK_BEGIN();
    ESP_LOGI(TAG, "Task Telemetria running");

    telemetria_init();

    static uint32_t seq = 0;    // static: no se reinicia si el supervisor reinicia la tarea
    size_t length;
    int64_t ultimo_lat_us = esp_timer_get_time();

    TASK_LOOP()
    {
        latido(T_TELEMETRIA);

        tlm_msg_t *msg = (tlm_msg_t *) xRingbufferReceive(rbuf_tlm, &length, pdMS_TO_TICKS(250));
        if (msg != NULL) {
            emitir(seq++, msg);
            vRingbufferReturnItem(rbuf_tlm, msg);
        }

        int64_t ahora = esp_timer_get_time();
        if (ahora - ultimo_lat_us >= 1000000) {
            ultimo_lat_us = ahora;
            tlm_msg_t lat = { .tipo = TLM_LAT };
            snprintf(lat.datos, sizeof(lat.datos), "%lld,%lu,%s",
                     (long long)(ahora / 1000), (unsigned long) ckpt_n_muestras,
                     estado_nombre(sistema->sys_state));
            emitir(seq++, &lat);
        }
    }

    ESP_LOGI(TAG, "Deteniendo la tarea ...");
    TASK_END();
}
