/******************************************************************************
* ARCHIVO : checkpoint.h
*
* QUÉ ES :
*       El "punto de guardado" del sistema, como en un videojuego.
*
*       Cada cierto número de medidas se hace una foto del estado (cuántas
*       medidas lleva, la última lectura, el estado...) y se guarda en la NVS,
*       una zona de la memoria que no se borra al apagar. Si el chip se
*       reinicia, al arrancar se carga la foto y se continúa desde ahí en vez
*       de empezar de cero.
*
*       Para que una foto estropeada no engañe al sistema:
*       - Cada foto lleva un número de versión, un número de orden y un código
*         de control (CRC16) que permite detectar si se ha alterado.
*       - Se guardan TRES copias. Al recuperarlas se votan bit a bit, igual que
*         el votador de los sensores: cada bit vale lo que digan al menos dos
*         copias. Así, aunque se estropeen bits distintos en las tres copias,
*         la votación reconstruye la foto original.
*       - Si aun así el resultado no es válido, se usa la copia válida más
*         reciente. Y después se reescriben las copias dañadas ("scrubbing").
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#ifndef __CHECKPOINT_H__
#define __CHECKPOINT_H__

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <esp_err.h>   // códigos de error de ESP-IDF (ESP_OK = todo bien)

// Número de copias que se guardan.
#define CKPT_COPIAS 3

// Contenido de la foto. "packed" obliga a guardar los campos seguidos, sin
// huecos entre ellos, para que el CRC y la votación trabajen siempre sobre
// los mismos 16 bytes.
typedef struct __attribute__((packed)) {
    uint16_t version;           // CKPT_VERSION (bytes 0-1)
    uint32_t seq;               // número de foto, sube en cada guardado (bytes 2-5)
    uint32_t n_muestras;        // medidas procesadas hasta ahora (bytes 6-9)
    uint16_t ultimo_lsb;        // última lectura votada (bytes 10-11)
    uint8_t  estado;            // estado del sistema al guardar (byte 12)
    uint8_t  sensor_defectuoso; // último diagnóstico de sensores (byte 13)
    uint16_t crc;               // código de control de todo lo anterior (bytes 14-15)
} ckpt_t;

// Resumen de lo que se encontró al intentar recuperar la foto al arrancar.
typedef struct {
    bool     recuperado;        // ¿se ha podido recuperar una foto válida?
    uint8_t  copias_validas;    // cuántas copias tenían el código de control correcto (0 a 3)
    bool     voto_ok;           // ¿la votación de las tres copias dio una foto válida?
    ckpt_t   ckpt;              // la foto recuperada (si recuperado es true)
} ckpt_recuperacion_t;

// Estado "en vivo" que se va a guardar. Lo actualizan el Monitor y el
// Comprobador. Está fuera de las tareas para que no se pierda si el
// supervisor reinicia alguna. "volatile" avisa de que varias tareas lo
// leen y escriben, para que siempre se lea el valor más reciente.
extern volatile uint32_t ckpt_n_muestras;
extern volatile uint16_t ckpt_ultimo_lsb;
extern volatile uint8_t  ckpt_sensor_defectuoso;

// Abre la zona de la memoria permanente donde se guardan las fotos.
esp_err_t checkpoint_init(void);
// Guarda una foto (las tres copias). Con interrumpir=true simula que se va
// la luz a mitad de guardado: escribe solo la primera copia y reinicia el chip.
esp_err_t checkpoint_guardar(uint8_t estado, bool interrumpir);
// Lee las tres copias, las vota y restaura el estado. Se usa al arrancar.
ckpt_recuperacion_t checkpoint_recuperar(void);
// Estropea a propósito una copia (0, 1 o 2), para las pruebas. Con
// mismo_bit=true estropea el mismo bit en todas las copias que se le pidan,
// un caso que la votación no puede arreglar.
esp_err_t checkpoint_corromper(uint8_t copia, bool mismo_bit);
// Borra las tres copias: el próximo arranque empezará de cero.
esp_err_t checkpoint_borrar(void);

// Votación bit a bit de tres bloques de bytes (también la usa el test de arranque).
void checkpoint_votar_bytes(const uint8_t *a, const uint8_t *b, const uint8_t *c,
                            uint8_t *salida, size_t len);
// Calcula el código de control de una foto (de todos sus campos menos el propio crc).
uint16_t checkpoint_crc(const ckpt_t *c);

#endif
