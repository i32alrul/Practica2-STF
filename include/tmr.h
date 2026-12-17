/******************************************************************************
* FILENAME : tmr.h
*
* DESCRIPTION :
*       Lógica pura del TMR de la P1 (votación y diagnóstico), separada de las
*       tareas para poder probarla con tests de respuesta conocida (POST y KAT)
*       sin depender de los sensores. También incluye el CRC16 que usan la
*       telemetría y el checkpoint.
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#ifndef __TMR_H__
#define __TMR_H__

#include <stdint.h>
#include <stddef.h>

// Resultado del diagnóstico del comprobador
typedef struct {
    uint8_t defectuoso;     // SENSOR_NINGUNO, 1, 2, 3 o SENSOR_CRITICO
    uint8_t nuevo_estado;   // NORMAL_MODE, DEGRADED_MODE o ERROR
} tmr_diag_t;

// Votación mayoritaria bit a bit: ((a&b)|(a&c)|(b&c)) & mask
uint16_t tmr_votar(uint16_t a, uint16_t b, uint16_t c, uint16_t mask);

// Diagnóstico del comprobador (rango + discrepancias por pares con la máscara)
tmr_diag_t tmr_diagnosticar(uint16_t a, uint16_t b, uint16_t c, uint16_t mask);

// CRC16-CCITT (polinomio 0x1021, valor inicial 0xFFFF). "123456789" -> 0x29B1
uint16_t crc16_ccitt(const void *datos, size_t len);

#endif
