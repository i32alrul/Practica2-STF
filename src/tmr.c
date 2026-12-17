/**********************************************************************
* FILENAME : tmr.c
*
* DESCRIPTION :
*       Votación, diagnóstico y CRC16. Es el mismo algoritmo de la P1,
*       movido a funciones puras para poder probarlo con entradas conocidas.
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <stdbool.h>

#include "config.h"
#include "tmr.h"
#include "fallos.h"

uint16_t tmr_votar(uint16_t a, uint16_t b, uint16_t c, uint16_t mask)
{
    uint16_t v = ((a & b) | (a & c) | (b & c)) & mask;

    // Fallo inyectado: el módulo votador calcula mal (se invierte el bit 6,
    // el menos significativo de los que entran en la votación)
    if (fallo_activo(F_VOTADOR_ERROR)) {
        v ^= 0x0040;
    }
    return v;
}

tmr_diag_t tmr_diagnosticar(uint16_t a, uint16_t b, uint16_t c, uint16_t mask)
{
    tmr_diag_t r;

    // Discrepancias por parejas bajo la máscara
    bool d12 = ((a ^ b) & mask) != 0;
    bool d13 = ((a ^ c) & mask) != 0;
    bool d23 = ((b ^ c) & mask) != 0;

    // Lecturas fuera del rango válido (sensor desconectado o en cortocircuito)
    bool f1 = (a < SENSOR_LSB_MIN) || (a > SENSOR_LSB_MAX);
    bool f2 = (b < SENSOR_LSB_MIN) || (b > SENSOR_LSB_MAX);
    bool f3 = (c < SENSOR_LSB_MIN) || (c > SENSOR_LSB_MAX);
    uint8_t n_fuera = f1 + f2 + f3;

    // Primero el rango y después las discrepancias
    if (n_fuera >= 2) {
        r.defectuoso = SENSOR_CRITICO;
        r.nuevo_estado = ERROR;
    } else if (n_fuera == 1) {
        bool discrepan_resto = f1 ? d23 : (f2 ? d13 : d12);
        if (discrepan_resto) {
            r.defectuoso = SENSOR_CRITICO;
            r.nuevo_estado = ERROR;
        } else {
            r.defectuoso = f1 ? 1 : (f2 ? 2 : 3);
            r.nuevo_estado = DEGRADED_MODE;
        }
    } else if (!d12 && !d13 && !d23) {
        r.defectuoso = SENSOR_NINGUNO;
        r.nuevo_estado = NORMAL_MODE;
    } else if (d12 && d13 && !d23) {
        r.defectuoso = 1;
        r.nuevo_estado = DEGRADED_MODE;
    } else if (d12 && d23 && !d13) {
        r.defectuoso = 2;
        r.nuevo_estado = DEGRADED_MODE;
    } else if (d13 && d23 && !d12) {
        r.defectuoso = 3;
        r.nuevo_estado = DEGRADED_MODE;
    } else {
        r.defectuoso = SENSOR_CRITICO;
        r.nuevo_estado = ERROR;
    }
    return r;
}

uint16_t crc16_ccitt(const void *datos, size_t len)
{
    const uint8_t *p = (const uint8_t *) datos;
    uint16_t crc = 0xFFFF;

    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t) p[i] << 8;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}
