/******************************************************************************
* ARCHIVO : tmr.h
*
* QUÉ ES :
*       Las "cuentas" del sistema TMR de la P1, separadas de las tareas.
*
*       TMR (Triple Modular Redundancy) significa medir lo mismo con tres
*       sensores y quedarse con lo que diga la mayoría: si uno se estropea,
*       los otros dos le ganan la votación.
*
*       Estas funciones solo hacen cálculos (reciben números y devuelven
*       números), así que se pueden examinar con valores cuya respuesta
*       correcta se conoce de antemano. Eso es lo que hacen el test de
*       arranque (POST) y el test periódico (KAT).
*
*       Aquí también está el CRC16, un "dígito de control" que usan la
*       telemetría y el checkpoint para detectar datos alterados.
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#ifndef __TMR_H__
#define __TMR_H__

#include <stdint.h>   // tipos de número con tamaño fijo (uint8_t, uint16_t...)
#include <stddef.h>   // tipo size_t (tamaños en bytes)

// Resultado del diagnóstico: qué sensor falla y a qué estado hay que pasar.
typedef struct {
    uint8_t defectuoso;     // SENSOR_NINGUNO, 1, 2, 3 o SENSOR_CRITICO
    uint8_t nuevo_estado;   // NORMAL_MODE, DEGRADED_MODE o ERROR
} tmr_diag_t;

// Votación por mayoría, cifra binaria a cifra binaria: cada bit del resultado
// vale lo que valga en al menos dos de las tres lecturas.
// Fórmula: ((a AND b) OR (a AND c) OR (b AND c)) AND máscara
uint16_t tmr_votar(uint16_t a, uint16_t b, uint16_t c, uint16_t mask);

// Diagnóstico: comprueba que cada lectura esté en un rango razonable y
// compara los sensores de dos en dos para saber cuál discrepa.
tmr_diag_t tmr_diagnosticar(uint16_t a, uint16_t b, uint16_t c, uint16_t mask);

// Calcula el CRC16 (variante CCITT) de un bloque de datos. Es un número de
// 16 bits que resume el contenido: si cambia un solo bit de los datos, el
// CRC sale distinto. Comprobación conocida: el texto "123456789" da 0x29B1.
uint16_t crc16_ccitt(const void *datos, size_t len);

#endif
