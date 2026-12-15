/**********************************************************************
* FILENAME : task_sensor.c       
*
* DESCRIPTION : 
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* AUTHOR :   Dr. Fernando Leon (fernando.leon@uco.es) University of Cordoba
******************************************************************************/

/*
    Circuito de cada termistor (1, 2 y 3).

   GPIO de alimentación (ver config.h)
     |
     |
  [ NTC ]  <-- Termistor 10K 
     |
     |-----------> ADC IN (GPIO34, GPIO35 o GPIO32. Ver config.h)
     |
  [ 10K ]  <-- R fija 10K
     |
    GND
**/

// libc 
#include <time.h>
#include <stdio.h>
#include <sys/time.h>
#include <string.h>

// freertos
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// espidf
#include <esp_system.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_adc/adc_oneshot.h>

// propias
#include "config.h"
#include "therm.h"

static const char *TAG = "STF_P1:task_sensor";

// esta tarea temporiza la lectura de un termistor. 
static SemaphoreHandle_t semSample = NULL;
static void tmrSampleCallback(void* arg)
{
    xSemaphoreGive(semSample);
}

// Tarea SENSOR
SYSTEM_TASK(TASK_SENSOR)
{   
    TASK_BEGIN();
    ESP_LOGI(TAG,"Task Sensor running");

    // Recibe los argumentos de configuración de la tarea y los desempaqueta
    task_sensor_args_t* ptr_args = (task_sensor_args_t*) TASK_ARGS;
    
    // --- NUEVO: Punteros a los dos buffers y recepción del parámetro N ---
    // Ahora leemos el buffer hacia el monitor y el buffer hacia el comprobador
    RingbufHandle_t* rbuf_monitor = ptr_args->rbuf_monitor; 
    RingbufHandle_t* rbuf_comprobador = ptr_args->rbuf_comprobador; 
    RingbufHandle_t* rbuf_votador = ptr_args->rbuf_votador;
    uint8_t frequency = ptr_args->freq;
    uint8_t N = ptr_args->n_periods; // Parámetro N para la comprobación periódica
    // ----------------------------------------------------------------------
    
    uint64_t period_us = 1000000 / frequency;

    // Estructura de datos para configurar la unidad ADC
    adc_oneshot_unit_handle_t adc_hdlr;
    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = THERMISTOR_ADC_UNIT,
        .clk_src = ADC_RTC_CLK_SRC_DEFAULT,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_cfg, &adc_hdlr));

    // Estructura de datos para configurar el canal de la unidad ADC
    adc_oneshot_chan_cfg_t channel_cfg = {
        .atten = ADC_ATTEN_DB_11, // Rango de 0 a 3.3V
        .bitwidth = ADC_BITWIDTH_12, // Resolución de 12 bits
    };
    // Se inicializan los canales
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_hdlr, THERMISTOR_ADC_CHANNEL, &channel_cfg));
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_hdlr, THERMISTOR2_ADC_CHANNEL, &channel_cfg));
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_hdlr, THERMISTOR3_ADC_CHANNEL, &channel_cfg));

    // >>> MODIFICADO: Instanciación del termistor 1 (Controlado, antes siempre encendido)
    therm_t t1;
    ESP_ERROR_CHECK(therm_config(&t1, adc_hdlr, THERMISTOR_ADC_CHANNEL, THERMISTOR_POWER_PIN));
    
    // Instanciación del termistor 2 (Controlado)
    therm_t t2;
    ESP_ERROR_CHECK(therm_config(&t2, adc_hdlr, THERMISTOR2_ADC_CHANNEL, THERMISTOR2_POWER_PIN));

    // >>> MODIFICADO: Instanciación del termistor 3 (Controlado, antes siempre encendido)
    therm_t t3;
    ESP_ERROR_CHECK(therm_config(&t3, adc_hdlr, THERMISTOR3_ADC_CHANNEL, THERMISTOR3_POWER_PIN));
    
    semSample = xSemaphoreCreateBinary();

    const esp_timer_create_args_t tmrSampleArgs = {
        .callback = &tmrSampleCallback,
        .name = "Timer Configuration"
    };

    esp_timer_handle_t tmrSample;
    ESP_ERROR_CHECK(esp_timer_create(&tmrSampleArgs, &tmrSample));
    ESP_ERROR_CHECK(esp_timer_start_periodic(tmrSample, period_us));
    
    void *ptr;
    
    // --- NUEVO: Instanciamos las estructuras para los diferentes mensajes ---
    monitor_msg_t msg_monitor; // Mensaje que enviaremos a la tarea Monitor
    sensor_to_comprobador_msg_t msg_comp; // Mensaje que enviaremos a la tarea Comprobador
    sensor_to_votador_msg_t msg_votador; // Mensaje que enviaremos a la tarea Votador
    
    uint32_t i = 0; // Contador de periodos de muestreo
    // ----------------------------------------------------------------------------

    // Loop
    TASK_LOOP()
    {
        if(xSemaphoreTake(semSample, ((1000/frequency)*1.2)/portTICK_PERIOD_MS))
        {   
            // >>> MODIFICADO: se enciende cada termistor y se espera a que se estabilice
            therm_power_on(t1);
            therm_power_on(t2);
            therm_power_on(t3);
            vTaskDelay(pdMS_TO_TICKS(10));

            // Se leen los valores en binario crudo (uint16_t)
            msg_votador.temp1 = therm_read_lsb(t1);
            msg_votador.temp2 = therm_read_lsb(t2);
            msg_votador.temp3 = therm_read_lsb(t3);

            // >>> MODIFICADO: se apagan los tres termistores tras la lectura
            therm_power_off(t1);
            therm_power_off(t2);
            therm_power_off(t3);

            // Se envían al Votador en cada periodo
            if (xRingbufferSendAcquire(*rbuf_votador, &ptr, sizeof(sensor_to_votador_msg_t), pdMS_TO_TICKS(100)) == pdTRUE) {
                memcpy(ptr, &msg_votador, sizeof(sensor_to_votador_msg_t));
                xRingbufferSendComplete(*rbuf_votador, ptr);
            }

            // Cada N periodos se envían también al Comprobador
            if (i % N == 0) {
                msg_comp.temp1 = msg_votador.temp1;
                msg_comp.temp2 = msg_votador.temp2;
                msg_comp.temp3 = msg_votador.temp3;

                if (xRingbufferSendAcquire(*rbuf_comprobador, &ptr, sizeof(sensor_to_comprobador_msg_t), pdMS_TO_TICKS(100)) == pdTRUE) {
                    memcpy(ptr, &msg_comp, sizeof(sensor_to_comprobador_msg_t));
                    xRingbufferSendComplete(*rbuf_comprobador, ptr);
                }
            }
            i++;
        }
        else
        {
            ESP_LOGI(TAG,"Watchdog (soft) failed");
            esp_restart();
        }
    }
    
    ESP_LOGI(TAG,"Deteniendo la tarea...");
    ESP_ERROR_CHECK(esp_timer_stop(tmrSample));
    ESP_ERROR_CHECK(esp_timer_delete(tmrSample));
    ESP_ERROR_CHECK(adc_oneshot_del_unit(adc_hdlr));
    TASK_END();
}