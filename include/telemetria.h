/******************************************************************************
* FILENAME : telemetria.h
*
* DESCRIPTION :
*       Telemetría por el puerto serie (UART0, el mismo cable USB del Monitor).
*       Cada trama es una línea de texto con formato fijo:
*
*           $TLM,<secuencia>,<tipo>,<datos>*<CRC16>
*
*       - '$' marca el inicio de trama (resincronización tras un error).
*       - <secuencia> sube de uno en uno: un salto indica una trama perdida.
*       - <tipo>: MED (medida), EST (cambio de estado), EVT (evento), LAT (latido).
*       - <CRC16> en hexadecimal (4 dígitos), CRC16-CCITT de todo lo que hay
*         entre '$' y '*' (sin incluirlos). Si no coincide, la trama está corrupta.
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#ifndef __TELEMETRIA_H__
#define __TELEMETRIA_H__

#include <stdint.h>

#define TLM_MAX_DATOS 96

typedef enum {
    TLM_MED,
    TLM_EST,
    TLM_EVT,
    TLM_LAT
} tlm_tipo_t;

// Crea el buffer de la telemetría. Se llama una vez desde INIT.
void telemetria_init(void);

// Encola una trama (no bloquea más de 10 ms). Se puede llamar desde cualquier tarea.
void telemetria_enviar(tlm_tipo_t tipo, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#endif
