/**********************************************************************
* FILENAME : task_sensor.c
*
* DESCRIPTION :
*       Muestreo periódico de los tres termistores (P1), con los añadidos de
*       la P2: latido para el supervisor, inyección de fallos por sensor y
*       recursos estáticos para que el supervisor pueda reiniciar la tarea.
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
  [ NTC ]  <-- Termistor 10K
     |
     |-----------> ADC IN (GPIO34, GPIO35 o GPIO32. Ver config.h)
     |
  [ 10K ]  <-- R fija 10K
     |
    GND
**/

// libc
#include <stdio.h>
#include <string.h>

// freertos
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// espidf
#include <esp_system.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_adc/adc_oneshot.h>

// propias
#include "config.h"
#include "therm.h"
#include "supervision.h"
#include "fallos.h"

static const char *TAG = "STF_P2:task_sensor";

// >>> P2: recursos estáticos. Si el supervisor reinicia la tarea (sin pasar
// por su código de parada), el temporizador y el ADC ya existen y se reutilizan.
static SemaphoreHandle_t semSample = NULL;
static esp_timer_handle_t tmrSample = NULL;
static adc_oneshot_unit_handle_t adc_hdlr = NULL;
static therm_t t1, t2, t3;
static bool iniciado = false;

static void tmrSampleCallback(void* arg)
{
    xSemaphoreGive(semSample);
}

static void sensor_iniciar(uint64_t period_us)
{
#ifndef STF_SIM_SENSORES
    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = THERMISTOR_ADC_UNIT,
        .clk_src = ADC_RTC_CLK_SRC_DEFAULT,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_cfg, &adc_hdlr));

    adc_oneshot_chan_cfg_t channel_cfg = {
        .atten = ADC_ATTEN_DB_12,     // Rango de 0 a 3.3V
        .bitwidth = ADC_BITWIDTH_12,  // Resolución de 12 bits
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_hdlr, THERMISTOR_ADC_CHANNEL, &channel_cfg));
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_hdlr, THERMISTOR2_ADC_CHANNEL, &channel_cfg));
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_hdlr, THERMISTOR3_ADC_CHANNEL, &channel_cfg));
#else
    ESP_LOGW(TAG, "Sensores SIMULADOS (compilado con STF_SIM_SENSORES)");
#endif

    // Los tres termistores se alimentan desde un GPIO (P1)
    ESP_ERROR_CHECK(therm_config(&t1, adc_hdlr, THERMISTOR_ADC_CHANNEL, THERMISTOR_POWER_PIN));
    ESP_ERROR_CHECK(therm_config(&t2, adc_hdlr, THERMISTOR2_ADC_CHANNEL, THERMISTOR2_POWER_PIN));
    ESP_ERROR_CHECK(therm_config(&t3, adc_hdlr, THERMISTOR3_ADC_CHANNEL, THERMISTOR3_POWER_PIN));

    semSample = xSemaphoreCreateBinary();

    const esp_timer_create_args_t tmrSampleArgs = {
        .callback = &tmrSampleCallback,
        .name = "Timer Configuration"
    };
    ESP_ERROR_CHECK(esp_timer_create(&tmrSampleArgs, &tmrSample));
    ESP_ERROR_CHECK(esp_timer_start_periodic(tmrSample, period_us));
    iniciado = true;
}

static void sensor_liberar(void)
{
    ESP_ERROR_CHECK(esp_timer_stop(tmrSample));
    ESP_ERROR_CHECK(esp_timer_delete(tmrSample));
#ifndef STF_SIM_SENSORES
    ESP_ERROR_CHECK(adc_oneshot_del_unit(adc_hdlr));
#endif
    vSemaphoreDelete(semSample);
    iniciado = false;
}

// Tarea SENSOR
SYSTEM_TASK(TASK_SENSOR)
{
    TASK_BEGIN();
    ESP_LOGI(TAG,"Task Sensor running");

    task_sensor_args_t* ptr_args = (task_sensor_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf_comprobador = ptr_args->rbuf_comprobador;
    RingbufHandle_t* rbuf_votador = ptr_args->rbuf_votador;
    uint8_t frequency = ptr_args->freq;
    uint8_t N = ptr_args->n_periods; // Cada N periodos actúa el comprobador

    if (!iniciado) {
        sensor_iniciar(1000000 / frequency);
    }

    void *ptr;
    sensor_to_comprobador_msg_t msg_comp;
    sensor_to_votador_msg_t msg_votador;
    static uint32_t i = 0; // Contador de periodos de muestreo

    TASK_LOOP()
    {
        if(xSemaphoreTake(semSample, ((1000/frequency)*1.2)/portTICK_PERIOD_MS))
        {
            latido(T_SENSOR);

            // Se enciende cada termistor y se espera a que se estabilice
            therm_power_on(t1);
            therm_power_on(t2);
            therm_power_on(t3);
            vTaskDelay(pdMS_TO_TICKS(10));

            // Lecturas en binario crudo (uint16_t)
            msg_votador.temp1 = therm_read_lsb(t1);
            msg_votador.temp2 = therm_read_lsb(t2);
            msg_votador.temp3 = therm_read_lsb(t3);

            therm_power_off(t1);
            therm_power_off(t2);
            therm_power_off(t3);

            // >>> P2: fallos inyectados por órdenes (equivale a desconectar el sensor)
            if (fallo_activo(F_SENSOR1)) msg_votador.temp1 = 0;
            if (fallo_activo(F_SENSOR2)) msg_votador.temp2 = 0;
            if (fallo_activo(F_SENSOR3)) msg_votador.temp3 = 0;

            // Al Votador en cada periodo
            if (xRingbufferSendAcquire(*rbuf_votador, &ptr, sizeof(sensor_to_votador_msg_t), pdMS_TO_TICKS(100)) == pdTRUE) {
                memcpy(ptr, &msg_votador, sizeof(sensor_to_votador_msg_t));
                xRingbufferSendComplete(*rbuf_votador, ptr);
            }

            // Al Comprobador cada N periodos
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
            // Watchdog software de la P1: el temporizador de muestreo no ha llegado
            ESP_LOGE(TAG,"Watchdog (soft) failed");
            esp_restart();
        }
    }

    ESP_LOGI(TAG,"Deteniendo la tarea...");
    sensor_liberar();
    TASK_END();
}
