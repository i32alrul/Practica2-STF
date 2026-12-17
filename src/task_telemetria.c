/**********************************************************************
* ARCHIVO : task_telemetria.c
*
* QUÉ HACE :
*       La tarea de telemetría (Parte 1, Apartado III).
*
*       Las demás tareas no escriben las tramas directamente: dejan un mensaje
*       en un buzón con telemetria_enviar(). Esta tarea los recoge uno a uno,
*       les pone el número de orden y el código de control, y los escribe por
*       el cable USB. Así nunca se mezclan dos tramas a medias y la numeración
*       es siempre correlativa.
*
*       Además, cada segundo envía un latido (trama LAT) aunque no pase nada,
*       para que quien escucha sepa que el sistema sigue vivo.
*
*       Formato:  $TLM,<número de orden>,<tipo>,<datos>*<CRC16 en hexadecimal>
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <stdio.h>       // escribir texto (printf, snprintf)
#include <stdarg.h>      // funciones con número variable de valores
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/ringbuf.h>

#include <esp_log.h>
#include <esp_timer.h>   // reloj: microsegundos desde el arranque

#include "config.h"
#include "telemetria.h"
#include "supervision.h"
#include "checkpoint.h"
#include "fallos.h"
#include "tmr.h"

static const char *TAG = "STF_P2:telemetria";

// Lo que se deja en el buzón: el tipo de trama y el texto de los datos.
typedef struct {
    tlm_tipo_t tipo;
    char datos[TLM_MAX_DATOS];
} tlm_msg_t;

// El buzón de la telemetría (NULL = todavía no existe).
static RingbufHandle_t rbuf_tlm = NULL;

// Texto de cada tipo de trama.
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

// Crea el buzón (solo la primera vez que se llama).
void telemetria_init(void)
{
    if (rbuf_tlm == NULL) {
        rbuf_tlm = xRingbufferCreate(BUFFER_SIZE, BUFFER_TYPE);
    }
}

// Deja un mensaje en el buzón. La pueden usar todas las tareas.
void telemetria_enviar(tlm_tipo_t tipo, const char *fmt, ...)
{
    // Si el buzón aún no existe (muy al principio del arranque), no se hace nada.
    if (rbuf_tlm == NULL) {
        return;
    }

    tlm_msg_t msg;
    msg.tipo = tipo;

    // Se rellena el texto de los datos, como en un printf.
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg.datos, sizeof(msg.datos), fmt, args);
    va_end(args);

    // Si el buzón está lleno se descarta la trama: la telemetría es
    // secundaria y nunca debe frenar a la tarea que la envía.
    if (xRingbufferSend(rbuf_tlm, &msg, sizeof(msg), pdMS_TO_TICKS(10)) != pdTRUE) {
        ESP_LOGW(TAG, "Buffer de telemetria lleno, trama descartada");
    }
}

// Compone una trama completa y la escribe por el cable USB.
static void emitir(uint32_t seq, const tlm_msg_t *msg)
{
    // 1) Se escribe el cuerpo: "TLM,<orden>,<tipo>,<datos>".
    char cuerpo[TLM_MAX_DATOS + 24];
    int n = snprintf(cuerpo, sizeof(cuerpo), "TLM,%lu,%s,%s",
                     (unsigned long) seq, tipo_texto(msg->tipo), msg->datos);
    if (n < 0) {
        return;
    }
    // Si no cabía entero, se cuenta solo lo que sí se ha escrito.
    if (n >= (int) sizeof(cuerpo)) {
        n = sizeof(cuerpo) - 1;
    }

    // 2) Se calcula el código de control del cuerpo.
    uint16_t crc = crc16_ccitt(cuerpo, n);

    // Avería de prueba: se cambia una letra DESPUÉS de calcular el código de
    // control, como si el cable hubiera estropeado un byte por el camino. El
    // receptor debe darse cuenta de que el código no cuadra.
    if (fallo_consumir(F_TLM_CORRUPTA)) {
        cuerpo[n - 1] ^= 0x01;
        ESP_LOGW(TAG, "[TLM] trama %lu corrompida a proposito", (unsigned long) seq);
    }

    // 3) Se escribe la trama: "$" + cuerpo + "*" + código en 4 cifras hexadecimales.
    printf("$%s*%04X\n", cuerpo, crc);
}

// La tarea.
SYSTEM_TASK(TASK_TELEMETRIA)
{
    TASK_BEGIN();
    ESP_LOGI(TAG, "Task Telemetria running");

    telemetria_init();

    // Número de orden de la siguiente trama. Es "static" para que no vuelva
    // a 0 si el supervisor reinicia esta tarea: la numeración debe seguir.
    static uint32_t seq = 0;
    size_t length;
    int64_t ultimo_lat_us = esp_timer_get_time();   // cuándo se envió el último latido

    TASK_LOOP()
    {
        // "Sigo viva" para el supervisor.
        latido(T_TELEMETRIA);

        // Se espera un mensaje del buzón durante un cuarto de segundo como mucho.
        tlm_msg_t *msg = (tlm_msg_t *) xRingbufferReceive(rbuf_tlm, &length, pdMS_TO_TICKS(250));
        if (msg != NULL) {
            emitir(seq++, msg);                    // se envía con el siguiente número
            vRingbufferReturnItem(rbuf_tlm, msg);  // y se libera su hueco en el buzón
        }

        // Si ha pasado un segundo desde el último latido, se envía otro con el
        // tiempo encendido (ms), las medidas procesadas y el estado actual.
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
