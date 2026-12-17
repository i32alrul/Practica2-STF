/******************************************************************************
* FILENAME : fallos.h
*
* DESCRIPTION :
*       Inyección de fallos controlada por órdenes del puerto serie (P2).
*       Cada fallo es un bit de una variable compartida que consultan las
*       tareas afectadas. Ningún fallo está activo por defecto.
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#ifndef __FALLOS_H__
#define __FALLOS_H__

#include <stdint.h>
#include <stdbool.h>

#define F_SENSOR1                (1u << 0)  // Fuerza la lectura del sensor 1 a 0
#define F_SENSOR2                (1u << 1)  // Fuerza la lectura del sensor 2 a 0
#define F_SENSOR3                (1u << 2)  // Fuerza la lectura del sensor 3 a 0
#define F_VOTADOR_CUELGA         (1u << 3)  // El votador deja de latir (transitorio)
#define F_VOTADOR_CUELGA_SIEMPRE (1u << 4)  // El votador no se recupera al reiniciarlo
#define F_VOTADOR_ERROR          (1u << 5)  // tmr_votar devuelve un valor erróneo
#define F_BITFLIP                (1u << 6)  // Invierte un bit en el dúplex temporal (1 vez)
#define F_TLM_CORRUPTA           (1u << 7)  // Corrompe una trama de telemetría (1 vez)
#define F_SUP_CUELGA             (1u << 8)  // El supervisor entra en un bucle infinito (TWDT)

#define F_TODOS                  0xFFFFFFFFu

void     fallo_activar(uint32_t f);
void     fallo_conmutar(uint32_t f);
void     fallo_limpiar(uint32_t f);
bool     fallo_activo(uint32_t f);
// Devuelve true y limpia el fallo si estaba activo (fallos de un solo uso)
bool     fallo_consumir(uint32_t f);
uint32_t fallos_actuales(void);

#endif
