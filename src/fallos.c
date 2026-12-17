/**********************************************************************
* FILENAME : fallos.c
*
* DESCRIPTION :
*       Banderas de inyección de fallos compartidas entre tareas.
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <freertos/FreeRTOS.h>

#include "fallos.h"

static volatile uint32_t fallos = 0;
static portMUX_TYPE fallos_mux = portMUX_INITIALIZER_UNLOCKED;

void fallo_activar(uint32_t f)
{
    taskENTER_CRITICAL(&fallos_mux);
    fallos |= f;
    taskEXIT_CRITICAL(&fallos_mux);
}

void fallo_conmutar(uint32_t f)
{
    taskENTER_CRITICAL(&fallos_mux);
    fallos ^= f;
    taskEXIT_CRITICAL(&fallos_mux);
}

void fallo_limpiar(uint32_t f)
{
    taskENTER_CRITICAL(&fallos_mux);
    fallos &= ~f;
    taskEXIT_CRITICAL(&fallos_mux);
}

bool fallo_activo(uint32_t f)
{
    return (fallos & f) != 0;
}

bool fallo_consumir(uint32_t f)
{
    bool activo;
    taskENTER_CRITICAL(&fallos_mux);
    activo = (fallos & f) != 0;
    fallos &= ~f;
    taskEXIT_CRITICAL(&fallos_mux);
    return activo;
}

uint32_t fallos_actuales(void)
{
    return fallos;
}
