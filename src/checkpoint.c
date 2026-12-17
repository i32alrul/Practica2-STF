/**********************************************************************
* ARCHIVO : checkpoint.c
*
* QUÉ HACE :
*       Guarda y recupera el punto de guardado (checkpoint) con tres copias
*       votadas (Partes 2 y 3). Ver checkpoint.h para la idea general.
*
*       Las tres copias se guardan en la memoria permanente (NVS) con los
*       nombres "ck0", "ck1" y "ck2", dentro de un apartado llamado "stf_ckpt".
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <stdio.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <esp_log.h>
#include <esp_system.h>   // esp_restart(): reiniciar el chip
#include <nvs.h>          // memoria permanente (NVS)

#include "config.h"
#include "checkpoint.h"
#include "telemetria.h"
#include "tmr.h"

static const char *TAG = "STF_P2:checkpoint";
// Nombre con el que se guarda cada copia.
static const char *CLAVES[CKPT_COPIAS] = {"ck0", "ck1", "ck2"};

static nvs_handle_t nvs = 0;             // acceso abierto a la memoria permanente (0 = sin abrir)
static uint32_t ckpt_seq = 0;            // número de la última foto guardada
// Turno para usar las copias: guardar, estropear o borrar desde dos tareas a
// la vez podría mezclar copias de fotos distintas. Con el turno, de una en una.
static SemaphoreHandle_t mutex = NULL;

// Estado en vivo (ver checkpoint.h). Empieza a cero.
volatile uint32_t ckpt_n_muestras = 0;
volatile uint16_t ckpt_ultimo_lsb = 0;
volatile uint8_t  ckpt_sensor_defectuoso = SENSOR_NINGUNO;

// Código de control de una foto: se calcula con todos sus bytes menos los
// dos últimos, que son donde se guarda el propio código.
uint16_t checkpoint_crc(const ckpt_t *c)
{
    return crc16_ccitt(c, offsetof(ckpt_t, crc));
}

// Una foto es válida si tiene la versión actual y su código de control cuadra.
static bool ckpt_valido(const ckpt_t *c)
{
    return c->version == CKPT_VERSION && c->crc == checkpoint_crc(c);
}

// Votación bit a bit de tres bloques de bytes, byte a byte. Es la misma
// fórmula del votador de sensores: cada bit vale lo que digan dos de tres.
void checkpoint_votar_bytes(const uint8_t *a, const uint8_t *b, const uint8_t *c,
                            uint8_t *salida, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        salida[i] = (a[i] & b[i]) | (a[i] & c[i]) | (b[i] & c[i]);
    }
}

// Abre la memoria permanente (solo la primera vez).
esp_err_t checkpoint_init(void)
{
    if (nvs != 0) {
        return ESP_OK;
    }
    mutex = xSemaphoreCreateMutex();
    return nvs_open("stf_ckpt", NVS_READWRITE, &nvs);
}

// Escribe una copia (todavía no queda grabada del todo: falta nvs_commit).
static esp_err_t escribir_copia(uint8_t i, const ckpt_t *c)
{
    return nvs_set_blob(nvs, CLAVES[i], c, sizeof(ckpt_t));
}

// Guarda una foto nueva en las tres copias.
esp_err_t checkpoint_guardar(uint8_t estado, bool interrumpir)
{
    xSemaphoreTake(mutex, portMAX_DELAY);   // se espera el turno
    // Se rellena la foto con el estado actual y un número de foto nuevo.
    ckpt_t c = {
        .version = CKPT_VERSION,
        .seq = ++ckpt_seq,
        .n_muestras = ckpt_n_muestras,
        .ultimo_lsb = ckpt_ultimo_lsb,
        .estado = estado,
        .sensor_defectuoso = ckpt_sensor_defectuoso,
    };
    c.crc = checkpoint_crc(&c);             // y su código de control

    // Se escriben las tres copias, una detrás de otra.
    for (uint8_t i = 0; i < CKPT_COPIAS; i++) {
        esp_err_t err = escribir_copia(i, &c);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "[CKP] error al escribir la copia %u: %s", i, esp_err_to_name(err));
            xSemaphoreGive(mutex);
            return err;
        }
        if (interrumpir && i == 0) {
            // Prueba de corte de luz a mitad de guardado: se graba solo la
            // copia 0 y se reinicia el chip. Las copias 1 y 2 se quedan con
            // la foto anterior, y al arrancar la votación debe elegir esa.
            nvs_commit(nvs);
            ESP_LOGW(TAG, "[CKP] corte simulado tras escribir la copia 0 (seq=%lu)",
                     (unsigned long) c.seq);
            fflush(stdout);
            esp_restart();
        }
    }
    // Se graban definitivamente las tres copias.
    esp_err_t err = nvs_commit(nvs);
    xSemaphoreGive(mutex);                  // se cede el turno
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "[CKP] guardado muestra=%lu seq=%lu",
                 (unsigned long) c.n_muestras, (unsigned long) c.seq);
        telemetria_enviar(TLM_EVT, "CKP_GUARDADO,%lu,%lu",
                          (unsigned long) c.n_muestras, (unsigned long) c.seq);
    }
    return err;
}

// Recupera la foto al arrancar.
ckpt_recuperacion_t checkpoint_recuperar(void)
{
    ckpt_recuperacion_t r;
    memset(&r, 0, sizeof(r));          // se empieza con el resumen a cero

    ckpt_t copia[CKPT_COPIAS];         // las tres copias leídas
    bool existe[CKPT_COPIAS];          // ¿se ha encontrado cada copia?
    bool valida[CKPT_COPIAS];          // ¿cuadra su código de control?
    uint8_t n_existen = 0;

    // 1) Se leen las tres copias y se comprueba cada una.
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

    // Sin ninguna copia: es la primera vez que se enciende (o se borró).
    if (n_existen == 0) {
        ESP_LOGI(TAG, "[CKP] sin checkpoint, arranque en frio");
        return r;
    }

    ESP_LOGI(TAG, "[CKP] copias validas=%u/%u", r.copias_validas, CKPT_COPIAS);

    // 2) Se votan las tres copias bit a bit.
    ckpt_t votado;
    checkpoint_votar_bytes((uint8_t *) &copia[0], (uint8_t *) &copia[1], (uint8_t *) &copia[2],
                           (uint8_t *) &votado, sizeof(ckpt_t));
    r.voto_ok = ckpt_valido(&votado);
    ESP_LOGI(TAG, "[CKP] voto bit a bit=%s", r.voto_ok ? "OK" : "FALLO");

    // 3) Se elige la foto que se va a usar.
    if (r.voto_ok) {
        // El resultado de la votación es válido: se usa ese.
        r.ckpt = votado;
        r.recuperado = true;
    } else if (r.copias_validas > 0) {
        // La votación no ha dado una foto válida (pasa si dos copias tienen
        // estropeado el mismo bit). Se usa la copia válida más reciente.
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
        // Ni la votación ni ninguna copia sirven: se empieza de cero.
        ESP_LOGE(TAG, "[CKP] checkpoint irrecuperable, arranque en frio");
        telemetria_enviar(TLM_EVT, "CKP_IRRECUPERABLE");
        return r;
    }

    // 4) Se restaura el estado en vivo a partir de la foto.
    ckpt_seq = r.ckpt.seq;
    ckpt_n_muestras = r.ckpt.n_muestras;
    ckpt_ultimo_lsb = r.ckpt.ultimo_lsb;
    ckpt_sensor_defectuoso = r.ckpt.sensor_defectuoso;

    ESP_LOGI(TAG, "[CKP] reanudando desde muestra %lu (seq=%lu)",
             (unsigned long) r.ckpt.n_muestras, (unsigned long) r.ckpt.seq);
    telemetria_enviar(TLM_EVT, "CKP_REANUDA,%lu,%lu,%u",
                      (unsigned long) r.ckpt.n_muestras, (unsigned long) r.ckpt.seq,
                      r.copias_validas);

    // 5) "Scrubbing": si alguna copia no coincide con la foto recuperada,
    //    se reescriben las tres para dejarlas todas sanas otra vez.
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

// Estropea una copia a propósito (para las pruebas).
esp_err_t checkpoint_corromper(uint8_t copia, bool mismo_bit)
{
    if (copia >= CKPT_COPIAS) {
        return ESP_ERR_INVALID_ARG;     // solo existen las copias 0, 1 y 2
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
    // Cada copia se estropea en un byte distinto (el 6, el 8 o el 10), para
    // que la votación pueda arreglarlo. Con mismo_bit se estropea siempre el
    // byte 7, y entonces dos copias fallan igual y la votación no basta.
    // Todos estos bytes están dentro de n_muestras y ultimo_lsb.
    uint8_t byte = mismo_bit ? 7 : (uint8_t)(6 + 2 * copia);
    ((uint8_t *) &c)[byte] ^= 0x01;     // se invierte el bit de menor peso de ese byte
    err = escribir_copia(copia, &c);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    xSemaphoreGive(mutex);
    ESP_LOGW(TAG, "[CKP] copia %u corrompida (byte %u)", copia, byte);
    return err;
}

// Borra las tres copias y pone a cero los contadores.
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
