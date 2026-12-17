/******************************************************************************
* ARCHIVO : supervision.h
*
* QUÉ ES :
*       Herramientas para detectar fallos del propio programa (Parte 1):
*
*       - Latidos: cada tarea avisa de que sigue viva; el supervisor
*         comprueba que nadie deje de latir.
*       - Cambio de estado con motivo: cuando algo pide cambiar de estado,
*         dice por qué, y el motivo queda escrito en el registro.
*       - Causa del último reinicio: al arrancar se averigua por qué se
*         reinició el chip (se apagó, se colgó, lo reinició el programa...).
*       - Exámenes con respuesta conocida: se les dan a las cuentas del
*         sistema unos datos cuyo resultado correcto se sabe de antemano. Si
*         el resultado no coincide, ese trozo del programa está mal.
*
* LICENCIA :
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

// Momento del último latido de cada tarea, en microsegundos desde que se
// encendió el chip. Hay un valor por cada tarea vigilada.
extern volatile int64_t latido_ultimo_us[N_TAREAS_VIGILADAS];
// Cada tarea vigilada llama a esta función en cada vuelta de su bucle:
// "sigo viva".
void latido(tarea_id_t id);
// Nombre de una tarea, para los mensajes ("sensor", "votador"...).
const char *tarea_nombre(tarea_id_t id);

/* Estados ------------------------------------------------------------------ */

// El sistema (lo crea main.c). Está aquí para que cualquier parte del
// programa pueda consultar el estado o pedir un cambio.
extern system_t *sistema;
// Nombre de un estado como texto ("NORMAL_MODE"...).
const char *estado_nombre(uint8_t estado);
// Pide un cambio de estado indicando el motivo. main.c lo anota así:
// "[EST] ANTERIOR -> NUEVO (motivo)", y también lo envía por telemetría.
void estado_solicitar(uint8_t nuevo, const char *motivo);
// Motivo del último cambio de estado pedido.
const char *estado_motivo(void);

/* Causa del último reinicio ------------------------------------------------ */

// Averigua por qué se reinició el chip, lo guarda en la memoria permanente
// junto con el número de arranques y lo escribe: "[RST] causa=SW arranques=4".
void reset_registrar(void);
// La causa averiguada, como texto.
const char *reset_causa_texto(void);

/* Exámenes con respuesta conocida ------------------------------------------ */

// Test de arranque (POST): examina el votador, el comprobador, el código de
// control, la memoria permanente y la votación de las fotos. Escribe una
// línea por examen ("[POST] votador OK") y el resultado final. Devuelve true
// si todo ha ido bien.
bool post_ejecutar(uint16_t mask);
// Examen del votador que el supervisor repite cada pocos segundos (KAT).
bool kat_votador(uint16_t mask);

#endif
