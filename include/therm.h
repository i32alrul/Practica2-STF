/******************************************************************************
* ARCHIVO : therm.h
*
* QUÉ ES :
*       Lista de operaciones para manejar un termistor: prepararlo, encenderlo,
*       apagarlo, leer su valor y convertir ese valor en grados.
*
*       Un termistor NTC es una resistencia que baja cuando sube la temperatura.
*       Se coloca en serie con una resistencia fija formando un "divisor de
*       tensión": la tensión del punto medio depende de la temperatura, y eso
*       es lo que mide el ESP32.
******************************************************************************/

#ifndef __THERM_H__
#define __THERM_H__
#include <esp_adc/adc_oneshot.h>   // lectura del convertidor analógico-digital (ADC)
#include <hal/adc_types.h>
#include <driver/gpio.h>           // manejo de los pines (GPIO)

// Datos del montaje y del termistor, usados para convertir la lectura en grados:
#define SERIES_RESISTANCE 10000     // resistencia fija del divisor: 10 kΩ
#define NOMINAL_RESISTANCE 10000    // resistencia del termistor a 25 ºC: 10 kΩ
#define NOMINAL_TEMPERATURE 298.15  // 25 ºC expresados en kelvin (25 + 273,15)
#define BETA_COEFFICIENT 3950       // constante β del termistor (dato del fabricante)

// Todo lo que hace falta saber de un termistor para poder leerlo.
typedef struct therm_conf_t
{
    adc_oneshot_unit_handle_t adc_hdlr;  // el convertidor ADC que lo lee
    adc_channel_t adc_channel;           // la entrada del ADC a la que está conectado
    gpio_num_t power_pin;                // pin que lo alimenta (GPIO_NUM_NC si no tiene)
    bool uses_power_pin;                 // ¿tiene pin de alimentación propio?
} therm_t;

// Prepara un termistor: apunta en qué entrada del ADC está y, si tiene pin de
// alimentación, lo configura como salida y lo deja apagado.
esp_err_t therm_config(therm_t* thermistor,
                       adc_oneshot_unit_handle_t adc,
                       adc_channel_t channel,
                       gpio_num_t power_pin);

float therm_read_t(therm_t thermistor);        // lee la temperatura en ºC
float therm_read_v (therm_t thermistor);       // lee la tensión en voltios
uint16_t therm_read_lsb(therm_t thermistor);   // lee el valor en bruto (0..4095)
float _therm_v2t(float v);                     // convierte voltios en ºC
float _therm_lsb2v(uint16_t lsb);              // convierte el valor en bruto en voltios

// Encienden y apagan el termistor (ponen su pin de alimentación a 3,3 V o a 0 V).
esp_err_t therm_power_on(therm_t thermistor);
esp_err_t therm_power_off(therm_t thermistor);

#endif
