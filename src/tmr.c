/**********************************************************************
* ARCHIVO : tmr.c
*
* QUÉ ES :
*       Las cuentas del sistema TMR: votación, diagnóstico de sensores y
*       código de control CRC16 (ver tmr.h). Es el mismo método de la P1,
*       sacado a funciones aparte para poder examinarlo con datos conocidos.
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
******************************************************************************/

#include <stdbool.h>

#include "config.h"
#include "tmr.h"
#include "fallos.h"

// Votación por mayoría bit a bit.
//
// Ejemplo con 4 bits: a = 1100, b = 1010, c = 1001
//   a AND b = 1000   (bits a 1 en a y en b)
//   a AND c = 1000
//   b AND c = 1000
//   unión (OR) de las tres = 1000 -> solo el primer bit está a 1 en al menos
//   dos lecturas. Una lectura que discrepa queda en minoría y no cuenta.
// Después se aplica la máscara para quedarse solo con los bits que importan.
uint16_t tmr_votar(uint16_t a, uint16_t b, uint16_t c, uint16_t mask)
{
    uint16_t v = ((a & b) | (a & c) | (b & c)) & mask;

    // Avería de prueba: si el interruptor F_VOTADOR_ERROR está encendido, el
    // resultado sale mal a propósito (se cambia el bit 6, el de menor peso de
    // los que se votan). Así se comprueba que el examen periódico lo detecta.
    if (fallo_activo(F_VOTADOR_ERROR)) {
        v ^= 0x0040;
    }
    return v;
}

// Diagnóstico de los tres sensores (a, b y c son las lecturas de los
// sensores 1, 2 y 3).
tmr_diag_t tmr_diagnosticar(uint16_t a, uint16_t b, uint16_t c, uint16_t mask)
{
    tmr_diag_t r;

    // ¿Discrepan dos sensores? Se comparan de dos en dos, solo en los bits de
    // la máscara. "^" (XOR) deja a 1 los bits en los que se diferencian;
    // si queda algún bit a 1 dentro de la máscara, discrepan.
    bool d12 = ((a ^ b) & mask) != 0;   // ¿difieren el 1 y el 2?
    bool d13 = ((a ^ c) & mask) != 0;   // ¿difieren el 1 y el 3?
    bool d23 = ((b ^ c) & mask) != 0;   // ¿difieren el 2 y el 3?

    // ¿Está alguna lectura fuera del rango razonable? (sensor desconectado o
    // en cortocircuito)
    bool f1 = (a < SENSOR_LSB_MIN) || (a > SENSOR_LSB_MAX);
    bool f2 = (b < SENSOR_LSB_MIN) || (b > SENSOR_LSB_MAX);
    bool f3 = (c < SENSOR_LSB_MIN) || (c > SENSOR_LSB_MAX);
    uint8_t n_fuera = f1 + f2 + f3;    // cuántos están fuera de rango

    // Primero se mira el rango y después las discrepancias.
    if (n_fuera >= 2) {
        // Dos o más sensores fuera de rango: no hay mayoría fiable.
        r.defectuoso = SENSOR_CRITICO;
        r.nuevo_estado = ERROR;
    } else if (n_fuera == 1) {
        // Un sensor fuera de rango: se sigue adelante si los otros dos coinciden.
        bool discrepan_resto = f1 ? d23 : (f2 ? d13 : d12);
        if (discrepan_resto) {
            r.defectuoso = SENSOR_CRITICO;
            r.nuevo_estado = ERROR;
        } else {
            r.defectuoso = f1 ? 1 : (f2 ? 2 : 3);
            r.nuevo_estado = DEGRADED_MODE;
        }
    } else if (!d12 && !d13 && !d23) {
        // Los tres coinciden: todo correcto.
        r.defectuoso = SENSOR_NINGUNO;
        r.nuevo_estado = NORMAL_MODE;
    } else if (d12 && d13 && !d23) {
        // El 1 discrepa de los otros dos, que coinciden entre sí: falla el 1.
        r.defectuoso = 1;
        r.nuevo_estado = DEGRADED_MODE;
    } else if (d12 && d23 && !d13) {
        // Falla el 2.
        r.defectuoso = 2;
        r.nuevo_estado = DEGRADED_MODE;
    } else if (d13 && d23 && !d12) {
        // Falla el 3.
        r.defectuoso = 3;
        r.nuevo_estado = DEGRADED_MODE;
    } else {
        // Discrepan los tres: no se sabe cuál está bien.
        r.defectuoso = SENSOR_CRITICO;
        r.nuevo_estado = ERROR;
    }
    return r;
}

// Código de control CRC16-CCITT.
//
// Se recorre el bloque de datos byte a byte. Cada byte se mezcla con el valor
// acumulado y se hacen 8 pasos de "dividir" por un número fijo (0x1021). El
// resto final es el CRC. Lo importante: cualquier cambio en los datos, aunque
// sea de un solo bit, cambia el resultado.
uint16_t crc16_ccitt(const void *datos, size_t len)
{
    const uint8_t *p = (const uint8_t *) datos;   // los datos, vistos como bytes
    uint16_t crc = 0xFFFF;                        // valor de partida

    for (size_t i = 0; i < len; i++) {            // para cada byte...
        crc ^= (uint16_t) p[i] << 8;              // ...se mezcla con el acumulado
        for (int b = 0; b < 8; b++) {             // ...y se procesan sus 8 bits
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}
