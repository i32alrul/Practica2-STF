/**********************************************************************
* ARCHIVO : fallos.c
*
* QUÉ ES :
*       El panel de interruptores de avería (ver fallos.h).
*
*       Varias tareas lo leen y lo cambian a la vez, en los dos núcleos. Para
*       que dos cambios simultáneos no se pisen, cada cambio se hace dentro de
*       una "sección crítica": mientras dura, nadie más puede tocar el panel.
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <freertos/FreeRTOS.h>

#include "fallos.h"

// Los interruptores (un bit cada uno). Empiezan todos apagados (0).
static volatile uint32_t fallos = 0;
// El "cerrojo" de la sección crítica.
static portMUX_TYPE fallos_mux = portMUX_INITIALIZER_UNLOCKED;

// Enciende los interruptores indicados ("|" pone esos bits a 1).
void fallo_activar(uint32_t f)
{
    taskENTER_CRITICAL(&fallos_mux);
    fallos |= f;
    taskEXIT_CRITICAL(&fallos_mux);
}

// Cambia los interruptores indicados ("^" invierte esos bits).
void fallo_conmutar(uint32_t f)
{
    taskENTER_CRITICAL(&fallos_mux);
    fallos ^= f;
    taskEXIT_CRITICAL(&fallos_mux);
}

// Apaga los interruptores indicados ("& ~" pone esos bits a 0).
void fallo_limpiar(uint32_t f)
{
    taskENTER_CRITICAL(&fallos_mux);
    fallos &= ~f;
    taskEXIT_CRITICAL(&fallos_mux);
}

// ¿Está encendido alguno de los interruptores indicados?
bool fallo_activo(uint32_t f)
{
    return (fallos & f) != 0;
}

// Mira si el interruptor estaba encendido y lo apaga, todo de una vez, para
// que el fallo ocurra una sola vez aunque varias tareas lo miren a la vez.
bool fallo_consumir(uint32_t f)
{
    bool activo;
    taskENTER_CRITICAL(&fallos_mux);
    activo = (fallos & f) != 0;
    fallos &= ~f;
    taskEXIT_CRITICAL(&fallos_mux);
    return activo;
}

// Todos los interruptores juntos, como un número (para la orden !status).
uint32_t fallos_actuales(void)
{
    return fallos;
}
