/**********************************************************************
* ARCHIVO : therm.c
*
* QUÉ ES :
*       Las operaciones para manejar un termistor (ver therm.h): prepararlo,
*       encenderlo, apagarlo, leerlo y convertir la lectura en grados.
******************************************************************************/

#include "therm.h"
#include <math.h>          // funciones matemáticas (logaritmo)
#include <esp_random.h>    // números aleatorios (para los sensores simulados)

// Prepara un termistor.
esp_err_t therm_config(therm_t* thermistor, adc_oneshot_unit_handle_t adc, adc_channel_t channel, gpio_num_t power_pin) {
    // Si no se ha indicado dónde guardar los datos, es un error.
    if (thermistor == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    // Se apunta qué convertidor y qué entrada del ADC lo leen.
    thermistor->adc_hdlr = adc;
    thermistor->adc_channel = channel;

    // Si tiene pin de alimentación, se configura ese pin como salida.
    if (power_pin != GPIO_NUM_NC) {
        thermistor->power_pin = power_pin;
        thermistor->uses_power_pin = true;

        gpio_config_t io_conf = {};
        io_conf.intr_type = GPIO_INTR_DISABLE;        // el pin no genera avisos
        io_conf.mode = GPIO_MODE_OUTPUT;              // el pin es una salida
        io_conf.pin_bit_mask = (1ULL << power_pin);   // cuál es el pin
        io_conf.pull_down_en = 0;                     // sin resistencias internas
        io_conf.pull_up_en = 0;
        gpio_config(&io_conf);

        // Empieza apagado (0 V): solo se enciende mientras se mide.
        gpio_set_level(power_pin, 0);
    } else {
        // Sin pin de alimentación: se deja anotado.
        thermistor->uses_power_pin = false;
        thermistor->power_pin = GPIO_NUM_NC;
    }

    return ESP_OK;
}

// Lee el valor en bruto del termistor (un número de 0 a 4095).
uint16_t therm_read_lsb(therm_t thermistor) {
#ifdef STF_SIM_SENSORES
    // Versión para el emulador QEMU, que no sabe imitar el ADC del ESP32.
    // Solo se usa si el programa se compila con STF_SIM_SENSORES (entorno
    // "qemu" de platformio.ini). Devuelve unos 25 ºC (2072) más o menos un
    // poco de ruido (de 2064 a 2080). Así los tres sensores coinciden en los
    // bits que se votan, como tres sensores sanos.
    (void) thermistor;
    return (uint16_t)(2064 + (esp_random() % 17));
#else
    // Versión para la placa real: se le pide al ADC una lectura.
    int raw_value = 0;
    adc_oneshot_read(thermistor.adc_hdlr, thermistor.adc_channel, &raw_value);
    return (uint16_t)raw_value;
#endif
}

// Convierte el valor en bruto en voltios. El ADC reparte de 0 a 3,3 V en
// 4096 escalones (de 0 a 4095), así que voltios = valor / 4095 * 3,3.
float _therm_lsb2v(uint16_t lsb) {
    return ((float)lsb / 4095.0f) * 3.3f;
}

// Convierte voltios en grados centígrados.
float _therm_v2t(float v) {
    // Sin tensión no se puede calcular (se dividiría por cero): se devuelve
    // el cero absoluto como señal de lectura imposible.
    if (v <= 0.001f) return -273.15f;
    // 1) Resistencia del termistor a partir de la tensión del divisor:
    //    R_ntc = R_fija * (3,3 / v - 1)
    float r_ntc = SERIES_RESISTANCE * ((3.3f / v) - 1.0f);
    // 2) Temperatura con la ecuación β del termistor (en kelvin):
    //    1/T = 1/T0 + (1/β) * ln(R / R0)
    float temp_kelvin = 1.0f / ((1.0f / NOMINAL_TEMPERATURE) +
                               (1.0f / BETA_COEFFICIENT) * log(r_ntc / NOMINAL_RESISTANCE));
    // 3) De kelvin a grados centígrados.
    return temp_kelvin - 273.15f;
}

// Lee la tensión (en voltios).
float therm_read_v(therm_t thermistor) {
    uint16_t lsb = therm_read_lsb(thermistor);
    return _therm_lsb2v(lsb);
}

// Lee la temperatura (en ºC).
float therm_read_t(therm_t thermistor) {
    float v = therm_read_v(thermistor);
    return _therm_v2t(v);
}


// Enciende el termistor: su pin de alimentación pasa a 3,3 V.
esp_err_t therm_power_on(therm_t thermistor) {
    if (thermistor.uses_power_pin) {
        return gpio_set_level(thermistor.power_pin, 1);
    }
    return ESP_OK;
}

// Apaga el termistor: su pin de alimentación pasa a 0 V.
esp_err_t therm_power_off(therm_t thermistor) {
    if (thermistor.uses_power_pin) {
        return gpio_set_level(thermistor.power_pin, 0);
    }
    return ESP_OK;
}
