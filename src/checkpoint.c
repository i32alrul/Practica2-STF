/**********************************************************************
* FILENAME : checkpoint.c
*
* DESCRIPTION :
*       Checkpointing en NVS con triple copia votada (P2, Partes 2 y 3).
*       Las tres copias se guardan como blobs "ck0", "ck1" y "ck2" en el
*       espacio de nombres "stf_ckpt".
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <stdio.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <esp_log.h>
#include <esp_system.h>
#include <nvs.h>

#include "config.h"
#include "checkpoint.h"
#include "telemetria.h"
#include "tmr.h"

static const char *TAG = "STF_P2:checkpoint";
static const char *CLAVES[CKPT_COPIAS] = {"ck0", "ck1", "ck2"};

static nvs_handle_t nvs = 0;
static uint32_t ckpt_seq = 0;
static SemaphoreHandle_t mutex = NULL;   // guardar/corromper/borrar desde varias tareas

volatile uint32_t ckpt_n_muestras = 0;
volatile uint16_t ckpt_ultimo_lsb = 0;
volatile uint8_t  ckpt_sensor_defectuoso = SENSOR_NINGUNO;

uint16_t checkpoint_crc(const ckpt_t *c)
{
    return crc16_ccitt(c, offsetof(ckpt_t, crc));
}

static bool ckpt_valido(const ckpt_t *c)
{
    return c->version == CKPT_VERSION && c->crc == checkpoint_crc(c);
}

void checkpoint_votar_bytes(const uint8_t *a, const uint8_t *b, const uint8_t *c,
                            uint8_t *salida, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        salida[i] = (a[i] & b[i]) | (a[i] & c[i]) | (b[i] & c[i]);
    }
}

esp_err_t checkpoint_init(void)
{
    if (nvs != 0) {
        return ESP_OK;
    }
    mutex = xSemaphoreCreateMutex();
    return nvs_open("stf_ckpt", NVS_READWRITE, &nvs);
}

static esp_err_t escribir_copia(uint8_t i, const ckpt_t *c)
{
    return nvs_set_blob(nvs, CLAVES[i], c, sizeof(ckpt_t));
}

esp_err_t checkpoint_guardar(uint8_t estado, bool interrumpir)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    ckpt_t c = {
        .version = CKPT_VERSION,
        .seq = ++ckpt_seq,
        .n_muestras = ckpt_n_muestras,
        .ultimo_lsb = ckpt_ultimo_lsb,
        .estado = estado,
        .sensor_defectuoso = ckpt_sensor_defectuoso,
    };
    c.crc = checkpoint_crc(&c);

    for (uint8_t i = 0; i < CKPT_COPIAS; i++) {
        esp_err_t err = escribir_copia(i, &c);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "[CKP] error al escribir la copia %u: %s", i, esp_err_to_name(err));
            xSemaphoreGive(mutex);
            return err;
        }
        if (interrumpir && i == 0) {
            // Corte de alimentación simulado en mitad del guardado: solo la
            // copia 0 tiene el checkpoint nuevo, las copias 1 y 2 el anterior.
            nvs_commit(nvs);
            ESP_LOGW(TAG, "[CKP] corte simulado tras escribir la copia 0 (seq=%lu)",
                     (unsigned long) c.seq);
            fflush(stdout);
            esp_restart();
        }
    }
    esp_err_t err = nvs_commit(nvs);
    xSemaphoreGive(mutex);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "[CKP] guardado muestra=%lu seq=%lu",
                 (unsigned long) c.n_muestras, (unsigned long) c.seq);
        telemetria_enviar(TLM_EVT, "CKP_GUARDADO,%lu,%lu",
                          (unsigned long) c.n_muestras, (unsigned long) c.seq);
    }
    return err;
}

ckpt_recuperacion_t checkpoint_recuperar(void)
{
    ckpt_recuperacion_t r;
    memset(&r, 0, sizeof(r));

    ckpt_t copia[CKPT_COPIAS];
    bool existe[CKPT_COPIAS];
    bool valida[CKPT_COPIAS];
    uint8_t n_existen = 0;

    for (uint8_t i = 0; i < CKPT_COPIAS; i++) {
        size_t len = sizeof(ckpt_t);
        memset(&copia[i], 0, sizeof(ckpt_t));
        esp_err_t err = nvs_get_blob(nvs, CLAVES[i], &copia[i], &len);
        existe[i] = (err == ESP_OK && len == sizeof(ckpt_t));
        valida[i] = existe[i] && ckpt_valido(&copia[i]);
        n_existen += existe[i];
        r.copias_validas += valida[i];
        if (existe[i] && !valida[i]) {
            ESP_LOGW(TAG, "[CKP] copia %u invalida (CRC)", i);
        }
    }

    if (n_existen == 0) {
        ESP_LOGI(TAG, "[CKP] sin checkpoint, arranque en frio");
        return r;
    }

    ESP_LOGI(TAG, "[CKP] copias validas=%u/%u", r.copias_validas, CKPT_COPIAS);

    // Votación bit a bit de las tres copias (como el votador de la P1)
    ckpt_t votado;
    checkpoint_votar_bytes((uint8_t *) &copia[0], (uint8_t *) &copia[1], (uint8_t *) &copia[2],
                           (uint8_t *) &votado, sizeof(ckpt_t));
    r.voto_ok = ckpt_valido(&votado);
    ESP_LOGI(TAG, "[CKP] voto bit a bit=%s", r.voto_ok ? "OK" : "FALLO");

    if (r.voto_ok) {
        r.ckpt = votado;
        r.recuperado = true;
    } else if (r.copias_validas > 0) {
        // El voto no da un CRC válido (dos copias dañadas en el mismo bit):
        // se usa la copia válida más reciente
        int mejor = -1;
        for (uint8_t i = 0; i < CKPT_COPIAS; i++) {
            if (valida[i] && (mejor < 0 || copia[i].seq > copia[mejor].seq)) {
                mejor = i;
            }
        }
        r.ckpt = copia[mejor];
        r.recuperado = true;
        ESP_LOGW(TAG, "[CKP] se usa la copia valida %d", mejor);
    } else {
        ESP_LOGE(TAG, "[CKP] checkpoint irrecuperable, arranque en frio");
        telemetria_enviar(TLM_EVT, "CKP_IRRECUPERABLE");
        return r;
    }

    // Se restaura el estado vivo
    ckpt_seq = r.ckpt.seq;
    ckpt_n_muestras = r.ckpt.n_muestras;
    ckpt_ultimo_lsb = r.ckpt.ultimo_lsb;
    ckpt_sensor_defectuoso = r.ckpt.sensor_defectuoso;

    ESP_LOGI(TAG, "[CKP] reanudando desde muestra %lu (seq=%lu)",
             (unsigned long) r.ckpt.n_muestras, (unsigned long) r.ckpt.seq);
    telemetria_enviar(TLM_EVT, "CKP_REANUDA,%lu,%lu,%u",
                      (unsigned long) r.ckpt.n_muestras, (unsigned long) r.ckpt.seq,
                      r.copias_validas);

    // Scrubbing: las copias que no coinciden con lo recuperado se reescriben
    bool reparar = false;
    for (uint8_t i = 0; i < CKPT_COPIAS; i++) {
        if (memcmp(&copia[i], &r.ckpt, sizeof(ckpt_t)) != 0) {
            reparar = true;
        }
    }
    if (reparar) {
        for (uint8_t i = 0; i < CKPT_COPIAS; i++) {
            escribir_copia(i, &r.ckpt);
        }
        nvs_commit(nvs);
        ESP_LOGW(TAG, "[CKP] copias reparadas");
    }
    return r;
}

esp_err_t checkpoint_corromper(uint8_t copia, bool mismo_bit)
{
    if (copia >= CKPT_COPIAS) {
        return ESP_ERR_INVALID_ARG;
    }
    ckpt_t c;
    size_t len = sizeof(ckpt_t);
    xSemaphoreTake(mutex, portMAX_DELAY);
    esp_err_t err = nvs_get_blob(nvs, CLAVES[copia], &c, &len);
    if (err != ESP_OK) {
        xSemaphoreGive(mutex);
        ESP_LOGW(TAG, "[CKP] la copia %u no existe todavia", copia);
        return err;
    }
    // Cada copia se daña en un byte distinto (6, 8 o 10) salvo con mismo_bit,
    // que daña siempre el byte 7. Todos caen dentro de n_muestras/ultimo_lsb.
    uint8_t byte = mismo_bit ? 7 : (uint8_t)(6 + 2 * copia);
    ((uint8_t *) &c)[byte] ^= 0x01;
    err = escribir_copia(copia, &c);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    xSemaphoreGive(mutex);
    ESP_LOGW(TAG, "[CKP] copia %u corrompida (byte %u)", copia, byte);
    return err;
}

esp_err_t checkpoint_borrar(void)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    for (uint8_t i = 0; i < CKPT_COPIAS; i++) {
        nvs_erase_key(nvs, CLAVES[i]);
    }
    ckpt_seq = 0;
    ckpt_n_muestras = 0;
    esp_err_t err = nvs_commit(nvs);
    xSemaphoreGive(mutex);
    ESP_LOGW(TAG, "[CKP] checkpoint borrado");
    return err;
}
