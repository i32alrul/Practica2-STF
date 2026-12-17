#include "therm.h"
#include <math.h>
#include <esp_random.h>

// MODIFICADO: Actualizamos la función para recibir y procesar el nuevo parámetro 'power_pin'
esp_err_t therm_config(therm_t* thermistor, adc_oneshot_unit_handle_t adc, adc_channel_t channel, gpio_num_t power_pin) {
    if (thermistor == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    
    thermistor->adc_hdlr = adc;
    thermistor->adc_channel = channel;
    
    // Si nos pasan un pin válido, lo configuramos como salida
    if (power_pin != GPIO_NUM_NC) {
        thermistor->power_pin = power_pin;
        thermistor->uses_power_pin = true;
        
        gpio_config_t io_conf = {};
        io_conf.intr_type = GPIO_INTR_DISABLE;
        io_conf.mode = GPIO_MODE_OUTPUT;
        io_conf.pin_bit_mask = (1ULL << power_pin);
        io_conf.pull_down_en = 0;
        io_conf.pull_up_en = 0;
        gpio_config(&io_conf);
        
        // Lo dejamos apagado (0) por defecto
        gpio_set_level(power_pin, 0); 
    } else {
        // Si no se usa pin de control, se indica en la estructura
        thermistor->uses_power_pin = false;
        thermistor->power_pin = GPIO_NUM_NC;
    }
    
    return ESP_OK;
}

uint16_t therm_read_lsb(therm_t thermistor) {
#ifdef STF_SIM_SENSORES
    // >>> P2: sensores simulados para el emulador QEMU, que no emula el ADC.
    // Unos 25 ºC (2072 LSB) con ±8 LSB de ruido: los tres caen en el mismo
    // intervalo de la máscara 0x0FC0 (2048..2111), como tres sensores sanos.
    (void) thermistor;
    return (uint16_t)(2064 + (esp_random() % 17));
#else
    int raw_value = 0;
    adc_oneshot_read(thermistor.adc_hdlr, thermistor.adc_channel, &raw_value);
    return (uint16_t)raw_value;
#endif
}

float _therm_lsb2v(uint16_t lsb) {
    return ((float)lsb / 4095.0f) * 3.3f;
}

float _therm_v2t(float v) {
    if (v <= 0.001f) return -273.15f; 
    float r_ntc = SERIES_RESISTANCE * ((3.3f / v) - 1.0f);
    float temp_kelvin = 1.0f / ((1.0f / NOMINAL_TEMPERATURE) + 
                               (1.0f / BETA_COEFFICIENT) * log(r_ntc / NOMINAL_RESISTANCE));
    return temp_kelvin - 273.15f;
}

float therm_read_v(therm_t thermistor) {
    uint16_t lsb = therm_read_lsb(thermistor);
    return _therm_lsb2v(lsb);
}

float therm_read_t(therm_t thermistor) {
    float v = therm_read_v(thermistor);
    return _therm_v2t(v);
}


// NUEVO: Función para encender el termistor (pone el puerto GPIO a 1)
esp_err_t therm_power_on(therm_t thermistor) {
    if (thermistor.uses_power_pin) {
        return gpio_set_level(thermistor.power_pin, 1);
    }
    return ESP_OK; 
}

// NUEVO: Función para apagar el termistor (pone el puerto GPIO a 0)
esp_err_t therm_power_off(therm_t thermistor) {
    if (thermistor.uses_power_pin) {
        return gpio_set_level(thermistor.power_pin, 0);
    }
    return ESP_OK; 
}