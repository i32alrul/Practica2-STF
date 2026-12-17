/**********************************************************************
* ARCHIVO : supervision.c
*
* QUÉ HACE :
*       Latidos, cambio de estado con motivo, causa del último reinicio y
*       exámenes con respuesta conocida (Parte 1). Ver supervision.h.
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <string.h>

#include <esp_log.h>
#include <esp_system.h>   // esp_reset_reason(): por qué se reinició el chip
#include <esp_timer.h>
#include <nvs.h>

#include "config.h"
#include "supervision.h"
#include "checkpoint.h"
#include "telemetria.h"
#include "tmr.h"

static const char *TAG = "STF_P2:supervision";

/* Latidos ------------------------------------------------------------------ */

// Momento del último latido de cada tarea (microsegundos desde el arranque).
volatile int64_t latido_ultimo_us[N_TAREAS_VIGILADAS];

// "Sigo viva": se apunta la hora actual en la casilla de esa tarea.
void latido(tarea_id_t id)
{
    if (id < N_TAREAS_VIGILADAS) {
        latido_ultimo_us[id] = esp_timer_get_time();
    }
}

// Nombre de cada tarea vigilada, en el mismo orden que tarea_id_t (config.h).
const char *tarea_nombre(tarea_id_t id)
{
    static const char *nombres[N_TAREAS_VIGILADAS] = {
        "sensor", "votador", "comprobador", "monitor", "telemetria"
    };
    return (id < N_TAREAS_VIGILADAS) ? nombres[id] : "?";
}

/* Estados ------------------------------------------------------------------ */

system_t *sistema = NULL;              // lo rellena main.c al arrancar
static char motivo[48] = "arranque";   // motivo del último cambio pedido

// Nombre de cada estado como texto.
const char *estado_nombre(uint8_t estado)
{
    switch (estado) {
        case INIT:          return "INIT";
        case NORMAL_MODE:   return "NORMAL_MODE";
        case DEGRADED_MODE: return "DEGRADED_MODE";
        case RECOVERY_MODE: return "RECOVERY_MODE";
        case ERROR:         return "ERROR";
        default:            return "?";
    }
}

// Pide un cambio de estado. Si ya se está en ese estado, no se hace nada.
void estado_solicitar(uint8_t nuevo, const char *m)
{
    if (sistema == NULL || sistema->sys_state == nuevo) {
        return;
    }
    // Se copia el motivo (cortándolo si es demasiado largo) y se deja el
    // aviso en el tablón de la máquina de estados.
    strncpy(motivo, m, sizeof(motivo) - 1);
    motivo[sizeof(motivo) - 1] = '\0';
    SWITCH_ST(sistema, nuevo);
}

const char *estado_motivo(void)
{
    return motivo;
}

/* Causa del último reinicio ------------------------------------------------ */

static const char *causa = "?";

// Traduce el código de causa de reinicio que da el chip a un texto corto.
static const char *reset_texto(esp_reset_reason_t r)
{
    switch (r) {
        case ESP_RST_POWERON:   return "POWERON";     // se acaba de encender
        case ESP_RST_EXT:       return "EXT";         // por una señal externa
        case ESP_RST_SW:        return "SW";          // lo pidió el propio programa
        case ESP_RST_PANIC:     return "PANIC";       // error grave del programa
        case ESP_RST_INT_WDT:   return "INT_WDT";     // watchdog de interrupciones
        case ESP_RST_TASK_WDT:  return "TASK_WDT";    // watchdog de tareas: una tarea se colgó
        case ESP_RST_WDT:       return "WDT";         // otro watchdog
        case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";   // al salir de modo de bajo consumo
        case ESP_RST_BROWNOUT:  return "BROWNOUT";    // bajó demasiado la tensión
        case ESP_RST_SDIO:      return "SDIO";        // por el bus SDIO
        default:                return "DESCONOCIDA";
    }
}

const char *reset_causa_texto(void)
{
    return causa;
}

// Averigua la causa del reinicio, cuenta los arranques y lo guarda todo en la
// memoria permanente (apartado "stf_rst").
void reset_registrar(void)
{
    esp_reset_reason_t r = esp_reset_reason();
    causa = reset_texto(r);

    uint32_t arranques = 0;
    nvs_handle_t h;
    if (nvs_open("stf_rst", NVS_READWRITE, &h) == ESP_OK) {
        nvs_get_u32(h, "arranques", &arranques);   // se lee el contador (0 si no existe)
        arranques++;                                // se suma este arranque
        nvs_set_u32(h, "arranques", arranques);
        nvs_set_u8(h, "ultima", (uint8_t) r);       // y se guarda la causa
        nvs_commit(h);
        nvs_close(h);
    }

    ESP_LOGI(TAG, "[RST] causa=%s arranques=%lu", causa, (unsigned long) arranques);
    telemetria_enviar(TLM_EVT, "RESET,%s,%lu", causa, (unsigned long) arranques);
}

/* Exámenes con respuesta conocida ------------------------------------------ */

// Examen del votador. Dos casos con solución conocida:
//  - Dos lecturas iguales (0x0A00) y una distinta (0x0123): debe ganar 0x0A00.
//  - Dos lecturas con todos los bits a 1 y una a 0: deben ganar los unos.
bool kat_votador(uint16_t mask)
{
    return tmr_votar(0x0A00, 0x0A00, 0x0123, mask) == (0x0A00 & mask)
        && tmr_votar(0x0FFF, 0x0000, 0x0FFF, mask) == (0x0FFF & mask);
}

// Examen del comprobador. Tres casos:
//  - Tres lecturas iguales: todo bien (NORMAL_MODE).
//  - El sensor 3 a 0: falla el 3 (DEGRADED_MODE).
//  - Los sensores 1 y 2 a 0: fallo grave (ERROR).
static bool kat_comprobador(uint16_t mask)
{
    tmr_diag_t d1 = tmr_diagnosticar(2072, 2072, 2072, mask);
    tmr_diag_t d2 = tmr_diagnosticar(2072, 2072, 0, mask);
    tmr_diag_t d3 = tmr_diagnosticar(0, 0, 2072, mask);
    return d1.nuevo_estado == NORMAL_MODE && d1.defectuoso == SENSOR_NINGUNO
        && d2.nuevo_estado == DEGRADED_MODE && d2.defectuoso == 3
        && d3.nuevo_estado == ERROR;
}

// Examen del código de control: el resultado para "123456789" es conocido.
static bool kat_crc16(void)
{
    return crc16_ccitt("123456789", 9) == 0x29B1;
}

// Examen de la memoria permanente: se escribe un número y se vuelve a leer.
static bool kat_nvs(void)
{
    nvs_handle_t h;
    uint32_t leido = 0;
    const uint32_t patron = 0xA5C3F00Du;   // un número cualquiera, con unos y ceros variados
    if (nvs_open("stf_post", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    bool ok = nvs_set_u32(h, "test", patron) == ESP_OK
           && nvs_commit(h) == ESP_OK
           && nvs_get_u32(h, "test", &leido) == ESP_OK
           && leido == patron;
    nvs_close(h);
    return ok;
}

// Examen de la votación de fotos: tres copias de una foto, una estropeada.
// La votación debe devolver la foto original.
static bool kat_voto_checkpoint(void)
{
    ckpt_t a = { .version = CKPT_VERSION, .seq = 7, .n_muestras = 1234,
                 .ultimo_lsb = 2048, .estado = NORMAL_MODE };
    a.crc = checkpoint_crc(&a);
    ckpt_t b = a, c = a, v;
    ((uint8_t *) &b)[6] ^= 0x10;   // se estropea un bit de la copia b
    checkpoint_votar_bytes((uint8_t *) &a, (uint8_t *) &b, (uint8_t *) &c,
                           (uint8_t *) &v, sizeof(ckpt_t));
    return memcmp(&v, &a, sizeof(ckpt_t)) == 0 && checkpoint_crc(&v) == v.crc;
}

// Escribe el resultado de un examen ("[POST] votador OK") y lo devuelve.
static bool post_paso(const char *nombre, bool ok)
{
    if (ok) {
        ESP_LOGI(TAG, "[POST] %s OK", nombre);
    } else {
        ESP_LOGE(TAG, "[POST] %s FALLO", nombre);
    }
    return ok;
}

// Test de arranque: todos los exámenes. Basta con que falle uno para que el
// resultado final sea FALLO ("&=" mantiene el false una vez que aparece).
bool post_ejecutar(uint16_t mask)
{
    bool ok = true;
    ok &= post_paso("votador", kat_votador(mask));
    ok &= post_paso("comprobador", kat_comprobador(mask));
    ok &= post_paso("crc16", kat_crc16());
    ok &= post_paso("nvs", kat_nvs());
    ok &= post_paso("voto_checkpoint", kat_voto_checkpoint());

    if (ok) {
        ESP_LOGI(TAG, "[POST] resultado OK");
    } else {
        ESP_LOGE(TAG, "[POST] resultado FALLO");
    }
    telemetria_enviar(TLM_EVT, "POST,%s", ok ? "OK" : "FALLO");
    return ok;
}
