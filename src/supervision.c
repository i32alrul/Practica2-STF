/**********************************************************************
* FILENAME : supervision.c
*
* DESCRIPTION :
*       Latidos, cambio de estado con motivo, causa del último reset y test
*       de arranque (POST). P2, Parte 1.
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <string.h>

#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <nvs.h>

#include "config.h"
#include "supervision.h"
#include "checkpoint.h"
#include "telemetria.h"
#include "tmr.h"

static const char *TAG = "STF_P2:supervision";

/* Latidos ------------------------------------------------------------------ */

volatile int64_t latido_ultimo_us[N_TAREAS_VIGILADAS];

void latido(tarea_id_t id)
{
    if (id < N_TAREAS_VIGILADAS) {
        latido_ultimo_us[id] = esp_timer_get_time();
    }
}

const char *tarea_nombre(tarea_id_t id)
{
    static const char *nombres[N_TAREAS_VIGILADAS] = {
        "sensor", "votador", "comprobador", "monitor", "telemetria"
    };
    return (id < N_TAREAS_VIGILADAS) ? nombres[id] : "?";
}

/* Estados ------------------------------------------------------------------ */

system_t *sistema = NULL;
static char motivo[48] = "arranque";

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

void estado_solicitar(uint8_t nuevo, const char *m)
{
    if (sistema == NULL || sistema->sys_state == nuevo) {
        return;
    }
    strncpy(motivo, m, sizeof(motivo) - 1);
    motivo[sizeof(motivo) - 1] = '\0';
    SWITCH_ST(sistema, nuevo);
}

const char *estado_motivo(void)
{
    return motivo;
}

/* Causa del último reset --------------------------------------------------- */

static const char *causa = "?";

static const char *reset_texto(esp_reset_reason_t r)
{
    switch (r) {
        case ESP_RST_POWERON:   return "POWERON";
        case ESP_RST_EXT:       return "EXT";
        case ESP_RST_SW:        return "SW";
        case ESP_RST_PANIC:     return "PANIC";
        case ESP_RST_INT_WDT:   return "INT_WDT";
        case ESP_RST_TASK_WDT:  return "TASK_WDT";
        case ESP_RST_WDT:       return "WDT";
        case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
        case ESP_RST_BROWNOUT:  return "BROWNOUT";
        case ESP_RST_SDIO:      return "SDIO";
        default:                return "DESCONOCIDA";
    }
}

const char *reset_causa_texto(void)
{
    return causa;
}

void reset_registrar(void)
{
    esp_reset_reason_t r = esp_reset_reason();
    causa = reset_texto(r);

    uint32_t arranques = 0;
    nvs_handle_t h;
    if (nvs_open("stf_rst", NVS_READWRITE, &h) == ESP_OK) {
        nvs_get_u32(h, "arranques", &arranques);
        arranques++;
        nvs_set_u32(h, "arranques", arranques);
        nvs_set_u8(h, "ultima", (uint8_t) r);
        nvs_commit(h);
        nvs_close(h);
    }

    ESP_LOGI(TAG, "[RST] causa=%s arranques=%lu", causa, (unsigned long) arranques);
    telemetria_enviar(TLM_EVT, "RESET,%s,%lu", causa, (unsigned long) arranques);
}

/* Tests de respuesta conocida ---------------------------------------------- */

bool kat_votador(uint16_t mask)
{
    // Un sensor discrepante (c) queda en minoría y no altera el resultado
    return tmr_votar(0x0A00, 0x0A00, 0x0123, mask) == (0x0A00 & mask)
        && tmr_votar(0x0FFF, 0x0000, 0x0FFF, mask) == (0x0FFF & mask);
}

static bool kat_comprobador(uint16_t mask)
{
    tmr_diag_t d1 = tmr_diagnosticar(2072, 2072, 2072, mask);
    tmr_diag_t d2 = tmr_diagnosticar(2072, 2072, 0, mask);
    tmr_diag_t d3 = tmr_diagnosticar(0, 0, 2072, mask);
    return d1.nuevo_estado == NORMAL_MODE && d1.defectuoso == SENSOR_NINGUNO
        && d2.nuevo_estado == DEGRADED_MODE && d2.defectuoso == 3
        && d3.nuevo_estado == ERROR;
}

static bool kat_crc16(void)
{
    return crc16_ccitt("123456789", 9) == 0x29B1;
}

static bool kat_nvs(void)
{
    nvs_handle_t h;
    uint32_t leido = 0;
    const uint32_t patron = 0xA5C3F00Du;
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

static bool kat_voto_checkpoint(void)
{
    ckpt_t a = { .version = CKPT_VERSION, .seq = 7, .n_muestras = 1234,
                 .ultimo_lsb = 2048, .estado = NORMAL_MODE };
    a.crc = checkpoint_crc(&a);
    ckpt_t b = a, c = a, v;
    ((uint8_t *) &b)[6] ^= 0x10;   // copia b dañada
    checkpoint_votar_bytes((uint8_t *) &a, (uint8_t *) &b, (uint8_t *) &c,
                           (uint8_t *) &v, sizeof(ckpt_t));
    return memcmp(&v, &a, sizeof(ckpt_t)) == 0 && checkpoint_crc(&v) == v.crc;
}

static bool post_paso(const char *nombre, bool ok)
{
    if (ok) {
        ESP_LOGI(TAG, "[POST] %s OK", nombre);
    } else {
        ESP_LOGE(TAG, "[POST] %s FALLO", nombre);
    }
    return ok;
}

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
