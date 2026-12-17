/******************************************************************************
* FILENAME : checkpoint.h
*
* DESCRIPTION :
*       Checkpointing del estado del sistema en NVS (memoria no volátil).
*
*       Parte 2: el estado se guarda cada CKPT_CADA_N muestras con versión,
*       número de secuencia y CRC16, y al arrancar se reanuda desde él.
*       Parte 3: se guardan tres copias y al recuperar se votan bit a bit
*       (la misma idea del votador de la P1). Si el voto no da un CRC válido
*       se usa la copia válida más reciente. Tras recuperar, las copias
*       dañadas se reescriben (scrubbing).
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#ifndef __CHECKPOINT_H__
#define __CHECKPOINT_H__

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <esp_err.h>

#define CKPT_COPIAS 3

// Contenido del checkpoint. Empaquetado para que el CRC y el voto bit a bit
// trabajen sobre bytes bien definidos.
typedef struct __attribute__((packed)) {
    uint16_t version;           // CKPT_VERSION
    uint32_t seq;               // Número de checkpoint (sube en cada guardado)
    uint32_t n_muestras;        // Muestras votadas procesadas hasta ahora
    uint16_t ultimo_lsb;        // Último valor votado
    uint8_t  estado;            // Estado de la máquina al guardar
    uint8_t  sensor_defectuoso; // Último diagnóstico del comprobador
    uint16_t crc;               // CRC16 de todos los campos anteriores
} ckpt_t;

// Resultado de la recuperación al arrancar
typedef struct {
    bool     recuperado;        // Hay checkpoint utilizable
    uint8_t  copias_validas;    // Copias con CRC correcto (0..3)
    bool     voto_ok;           // El voto bit a bit dio un CRC válido
    ckpt_t   ckpt;              // Checkpoint recuperado (si recuperado)
} ckpt_recuperacion_t;

// Estado vivo que se guarda (lo actualiza el monitor). Global para que
// sobreviva al reinicio de una tarea por parte del supervisor.
extern volatile uint32_t ckpt_n_muestras;
extern volatile uint16_t ckpt_ultimo_lsb;
extern volatile uint8_t  ckpt_sensor_defectuoso;

esp_err_t checkpoint_init(void);
// Guarda las 3 copias. Con interrumpir=true simula un corte de alimentación:
// escribe solo la primera copia y reinicia el chip.
esp_err_t checkpoint_guardar(uint8_t estado, bool interrumpir);
ckpt_recuperacion_t checkpoint_recuperar(void);
// Invierte un bit de la copia indicada (0..2). Con mismo_bit=true el bit es
// el mismo para todas las copias (para provocar un fallo que el voto no tapa).
esp_err_t checkpoint_corromper(uint8_t copia, bool mismo_bit);
esp_err_t checkpoint_borrar(void);

// Votación bit a bit de tres bloques de bytes (también la usa el POST)
void checkpoint_votar_bytes(const uint8_t *a, const uint8_t *b, const uint8_t *c,
                            uint8_t *salida, size_t len);
uint16_t checkpoint_crc(const ckpt_t *c);

#endif
