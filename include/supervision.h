/******************************************************************************
* FILENAME : supervision.h
*
* DESCRIPTION :
*       Utilidades de la Parte 1 de la P2 (detección de fallos de software):
*       latidos de las tareas, cambio de estado con motivo, causa del último
*       reset y test de arranque (POST).
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#ifndef __SUPERVISION_H__
#define __SUPERVISION_H__

#include <stdint.h>
#include <stdbool.h>

#include "config.h"
#include "system.h"

/* Latidos ------------------------------------------------------------------ */

// Instante (us desde el arranque) del último latido de cada tarea vigilada
extern volatile int64_t latido_ultimo_us[N_TAREAS_VIGILADAS];
// Cada tarea vigilada llama a esta función en cada vuelta de su bucle
void latido(tarea_id_t id);
const char *tarea_nombre(tarea_id_t id);

/* Estados ------------------------------------------------------------------ */

// Sistema global (lo crea main) para poder cambiar de estado desde cualquier sitio
extern system_t *sistema;
const char *estado_nombre(uint8_t estado);
// Pide un cambio de estado indicando el motivo, que main registra en el log
// y en la telemetría: "[EST] ANTERIOR -> NUEVO (motivo)"
void estado_solicitar(uint8_t nuevo, const char *motivo);
const char *estado_motivo(void);

/* Causa del último reset --------------------------------------------------- */

// Lee esp_reset_reason(), la registra en NVS junto con el número de arranques
// y la imprime: "[RST] causa=SW arranques=4"
void reset_registrar(void);
const char *reset_causa_texto(void);

/* Tests de respuesta conocida ---------------------------------------------- */

// Test de arranque completo (votador, comprobador, CRC16, NVS y voto del
// checkpoint). Imprime "[POST] <modulo> OK|FALLO" y "[POST] resultado OK|FALLO".
bool post_ejecutar(uint16_t mask);
// Test periódico del votador (lo usa el supervisor)
bool kat_votador(uint16_t mask);

#endif
