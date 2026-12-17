/******************************************************************************
* ARCHIVO : telemetria.h
*
* QUÉ ES :
*       La telemetría: mensajes que el ESP32 envía por el cable USB para que
*       un ordenador sepa en todo momento qué está pasando (medidas, cambios
*       de estado, fallos detectados...).
*
*       Cada mensaje ("trama") es una línea de texto con este formato:
*
*           $TLM,<número de orden>,<tipo>,<datos>*<código de control>
*
*       Por ejemplo:  $TLM,4,MED,2048,25.01,1,NORMAL_MODE*CEAC
*
*       - '$' marca el principio de cada trama. Si llega algo estropeado, el
*         receptor sabe dónde empieza la siguiente.
*       - El número de orden sube de uno en uno. Si el receptor ve que se
*         salta un número, sabe que se ha perdido una trama.
*       - El tipo dice qué contiene: MED (medida), EST (cambio de estado),
*         EVT (evento, por ejemplo un fallo) o LAT (latido: "sigo vivo").
*       - El código de control (CRC16, 4 cifras hexadecimales) se calcula con
*         todo lo que hay entre '$' y '*'. El receptor lo vuelve a calcular:
*         si no coincide, la trama se ha estropeado por el camino.
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#ifndef __TELEMETRIA_H__
#define __TELEMETRIA_H__

#include <stdint.h>

// Longitud máxima de la parte de datos de una trama (en caracteres).
#define TLM_MAX_DATOS 96

// Tipos de trama.
typedef enum {
    TLM_MED,   // medida de temperatura
    TLM_EST,   // cambio de estado del sistema
    TLM_EVT,   // evento (reinicio, fallo detectado, checkpoint guardado...)
    TLM_LAT    // latido: el sistema sigue vivo
} tlm_tipo_t;

// Prepara el buzón donde las tareas dejan sus mensajes. Se llama una vez al arrancar.
void telemetria_init(void);

// Deja un mensaje en el buzón para que la tarea de telemetría lo envíe.
// Se escribe igual que un printf: un texto con huecos (%u, %s...) y los
// valores que van en esos huecos. Nunca hace esperar más de 10 ms a quien
// lo llama: si el buzón está lleno, el mensaje se descarta.
void telemetria_enviar(tlm_tipo_t tipo, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#endif
