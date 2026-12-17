/******************************************************************************
* ARCHIVO : fallos.h
*
* QUÉ ES :
*       Un panel de "interruptores de avería" para probar el sistema.
*
*       Para comprobar que el sistema detecta y corrige fallos hay que
*       provocarlos. Cada interruptor provoca un fallo concreto (un sensor que
*       lee 0, una tarea que se cuelga...). Se encienden con órdenes escritas
*       por el cable USB (ver task_comandos.c) y las tareas afectadas los
*       consultan. Al arrancar, todos están apagados.
*
*       Técnicamente, todos los interruptores se guardan en un único número de
*       32 bits: cada bit es un interruptor (1 = encendido, 0 = apagado).
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#ifndef __FALLOS_H__
#define __FALLOS_H__

#include <stdint.h>
#include <stdbool.h>   // tipo bool: verdadero (true) o falso (false)

// Cada interruptor es un bit distinto. "1u << n" es el número con solo el
// bit n a 1 (1, 2, 4, 8, 16...), así que no se pisan entre sí.
#define F_SENSOR1                (1u << 0)  // El sensor 1 lee 0 (como si estuviera desconectado)
#define F_SENSOR2                (1u << 1)  // El sensor 2 lee 0
#define F_SENSOR3                (1u << 2)  // El sensor 3 lee 0
#define F_VOTADOR_CUELGA         (1u << 3)  // El votador se queda parado (se arregla al reiniciarlo)
#define F_VOTADOR_CUELGA_SIEMPRE (1u << 4)  // El votador se queda parado y no se arregla nunca
#define F_VOTADOR_ERROR          (1u << 5)  // El votador sigue funcionando pero calcula mal
#define F_BITFLIP                (1u << 6)  // Se cambia un bit en un cálculo de temperatura (una vez)
#define F_TLM_CORRUPTA           (1u << 7)  // Se estropea un mensaje de telemetría (una vez)
#define F_SUP_CUELGA             (1u << 8)  // El supervisor se queda atascado para siempre

// Todos los bits a 1: sirve para apagar todos los interruptores de golpe.
#define F_TODOS                  0xFFFFFFFFu

void     fallo_activar(uint32_t f);    // enciende el interruptor (o los indicados)
void     fallo_conmutar(uint32_t f);   // lo cambia: si estaba encendido lo apaga y al revés
void     fallo_limpiar(uint32_t f);    // lo apaga
bool     fallo_activo(uint32_t f);     // ¿está encendido?
// Para fallos de "una sola vez": dice si estaba encendido y lo apaga en el
// mismo paso, para que el fallo ocurra exactamente una vez.
bool     fallo_consumir(uint32_t f);
uint32_t fallos_actuales(void);        // todos los interruptores, como un número

#endif
