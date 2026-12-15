#ifndef __THERM_H__
#define __THERM_H__
#include <esp_adc/adc_oneshot.h>
#include <hal/adc_types.h>

// MODIFICADO: Añadimos la librería para manejar los puertos GPIO
#include <driver/gpio.h> 

#define SERIES_RESISTANCE 10000 
#define NOMINAL_RESISTANCE 10000 
#define NOMINAL_TEMPERATURE 298.15 
#define BETA_COEFFICIENT 3950 

// MODIFICADO: Añadimos el pin y un indicador a la estructura del termistor
typedef struct therm_conf_t
{
    adc_oneshot_unit_handle_t adc_hdlr;
    adc_channel_t adc_channel;
    gpio_num_t power_pin; // Pin de alimentación (o GPIO_NUM_NC si no se usa)
    bool uses_power_pin;  // Indica si tiene control de encendido
} therm_t;

// MODIFICADO: La función de configuración ahora recibe un cuarto parámetro (el pin)
esp_err_t therm_config(therm_t* thermistor, 
                       adc_oneshot_unit_handle_t adc, 
                       adc_channel_t channel,
                       gpio_num_t power_pin);

float therm_read_t(therm_t thermistor);
float therm_read_v (therm_t thermistor);
uint16_t therm_read_lsb(therm_t thermistor);
float _therm_v2t(float v);
float _therm_lsb2v(uint16_t lsb);

// NUEVO: Funciones para encender (poner a 1) y apagar (poner a 0) el pin
esp_err_t therm_power_on(therm_t thermistor);
esp_err_t therm_power_off(therm_t thermistor);

#endif