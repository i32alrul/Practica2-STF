/**********************************************************************
* ARCHIVO : task_sensor.c
*
* QUÉ HACE :
*       La tarea que mide. Una vez por segundo:
*         1) enciende los tres termistores,
*         2) espera 10 ms a que la tensión se estabilice,
*         3) lee los tres valores y los apaga,
*         4) envía las tres lecturas al Votador (siempre) y al Comprobador
*            (una de cada N veces).
*
*       Novedades de la P2: avisa de que sigue viva (latido), puede simular
*       un sensor averiado y está preparada para que el supervisor la reinicie.
*
*       Montaje de cada termistor (1, 2 y 3):
*
*          GPIO de alimentación (ver config.h)
*            |
*         [ NTC ]   termistor de 10 kΩ
*            |
*            |-----------> entrada del ADC (GPIO34, GPIO35 o GPIO32)
*            |
*         [ 10K ]   resistencia fija de 10 kΩ
*            |
*           GND
*
* LICENCIA :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* AUTOR :    Dr. Fernando Leon (fernando.leon@uco.es) University of Cordoba
******************************************************************************/

#include <stdio.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <esp_system.h>
#include <esp_log.h>
#include <esp_timer.h>              // temporizador que marca el ritmo de las medidas
#include <esp_adc/adc_oneshot.h>    // convertidor analógico-digital

#include "config.h"
#include "therm.h"
#include "supervision.h"
#include "fallos.h"

static const char *TAG = "STF_P2:task_sensor";

// Recursos de la tarea. Están fuera de la función para que, si el supervisor
// reinicia la tarea, se reutilicen en lugar de crearse otra vez (el
// temporizador y el ADC solo se pueden preparar una vez).
static SemaphoreHandle_t semSample = NULL;        // señal de "toca medir"
static esp_timer_handle_t tmrSample = NULL;       // temporizador que da esa señal
static adc_oneshot_unit_handle_t adc_hdlr = NULL; // el convertidor ADC
static therm_t t1, t2, t3;                        // los tres termistores
static bool iniciado = false;                     // ¿ya está todo preparado?

// Se ejecuta cada vez que salta el temporizador: da la señal de "toca medir".
static void tmrSampleCallback(void* arg)
{
    xSemaphoreGive(semSample);
}

// Prepara el ADC, los termistores y el temporizador. "period_us" es el tiempo
// entre medidas, en microsegundos.
static void sensor_iniciar(uint64_t period_us)
{
#ifndef STF_SIM_SENSORES
    // Placa real: se prepara el convertidor ADC número 1...
    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = THERMISTOR_ADC_UNIT,
        .clk_src = ADC_RTC_CLK_SRC_DEFAULT,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_cfg, &adc_hdlr));

    // ...y sus tres entradas, con el rango completo de 0 a 3,3 V y 12 bits
    // de precisión (valores de 0 a 4095).
    adc_oneshot_chan_cfg_t channel_cfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_hdlr, THERMISTOR_ADC_CHANNEL, &channel_cfg));
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_hdlr, THERMISTOR2_ADC_CHANNEL, &channel_cfg));
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_hdlr, THERMISTOR3_ADC_CHANNEL, &channel_cfg));
#else
    // Emulador: no hay ADC; las lecturas las inventa therm.c.
    ESP_LOGW(TAG, "Sensores SIMULADOS (compilado con STF_SIM_SENSORES)");
#endif

    // Cada termistor con su entrada del ADC y su pin de alimentación.
    // ESP_ERROR_CHECK detiene el programa si algo falla al prepararlo.
    ESP_ERROR_CHECK(therm_config(&t1, adc_hdlr, THERMISTOR_ADC_CHANNEL, THERMISTOR_POWER_PIN));
    ESP_ERROR_CHECK(therm_config(&t2, adc_hdlr, THERMISTOR2_ADC_CHANNEL, THERMISTOR2_POWER_PIN));
    ESP_ERROR_CHECK(therm_config(&t3, adc_hdlr, THERMISTOR3_ADC_CHANNEL, THERMISTOR3_POWER_PIN));

    semSample = xSemaphoreCreateBinary();

    // Temporizador que salta una vez por periodo y da la señal de medir.
    const esp_timer_create_args_t tmrSampleArgs = {
        .callback = &tmrSampleCallback,
        .name = "Timer Configuration"
    };
    ESP_ERROR_CHECK(esp_timer_create(&tmrSampleArgs, &tmrSample));
    ESP_ERROR_CHECK(esp_timer_start_periodic(tmrSample, period_us));
    iniciado = true;
}

// Libera todo lo que preparó sensor_iniciar (cuando la tarea se detiene).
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

// La tarea.
SYSTEM_TASK(TASK_SENSOR)
{
    TASK_BEGIN();
    ESP_LOGI(TAG,"Task Sensor running");

    // Datos recibidos al arrancar (ver main.c).
    task_sensor_args_t* ptr_args = (task_sensor_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf_comprobador = ptr_args->rbuf_comprobador;
    RingbufHandle_t* rbuf_votador = ptr_args->rbuf_votador;
    uint8_t frequency = ptr_args->freq;   // medidas por segundo
    uint8_t N = ptr_args->n_periods;      // el Comprobador recibe una de cada N medidas

    // Solo la primera vez: preparar ADC y temporizador.
    // Un segundo dividido entre la frecuencia = tiempo entre medidas.
    if (!iniciado) {
        sensor_iniciar(1000000 / frequency);
    }

    void *ptr;                               // hueco reservado en un buzón
    sensor_to_comprobador_msg_t msg_comp;    // mensaje para el Comprobador
    sensor_to_votador_msg_t msg_votador;     // mensaje para el Votador
    static uint32_t i = 0;                   // número de medidas hechas

    TASK_LOOP()
    {
        // Se espera la señal de "toca medir". Si no llega en 1,2 periodos, el
        // temporizador ha fallado (watchdog de la P1) y se reinicia el chip.
        if(xSemaphoreTake(semSample, ((1000/frequency)*1.2)/portTICK_PERIOD_MS))
        {
            // "Sigo viva" para el supervisor.
            latido(T_SENSOR);

            // Se encienden los tres termistores y se esperan 10 ms.
            therm_power_on(t1);
            therm_power_on(t2);
            therm_power_on(t3);
            vTaskDelay(pdMS_TO_TICKS(10));

            // Lecturas en bruto (0..4095).
            msg_votador.temp1 = therm_read_lsb(t1);
            msg_votador.temp2 = therm_read_lsb(t2);
            msg_votador.temp3 = therm_read_lsb(t3);

            // Se apagan para que no se calienten con su propia corriente.
            therm_power_off(t1);
            therm_power_off(t2);
            therm_power_off(t3);

            // Averías de prueba: un sensor "desconectado" lee 0.
            if (fallo_activo(F_SENSOR1)) msg_votador.temp1 = 0;
            if (fallo_activo(F_SENSOR2)) msg_votador.temp2 = 0;
            if (fallo_activo(F_SENSOR3)) msg_votador.temp3 = 0;

            // Al Votador, en cada medida. Se reserva un hueco en su buzón
            // (esperando 100 ms como mucho), se copia el mensaje y se entrega.
            if (xRingbufferSendAcquire(*rbuf_votador, &ptr, sizeof(sensor_to_votador_msg_t), pdMS_TO_TICKS(100)) == pdTRUE) {
                memcpy(ptr, &msg_votador, sizeof(sensor_to_votador_msg_t));
                xRingbufferSendComplete(*rbuf_votador, ptr);
            }

            // Al Comprobador, una de cada N medidas ("%" es el resto de la
            // división: i % N == 0 ocurre en las medidas 0, N, 2N...).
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
            // El temporizador no ha dado la señal a tiempo: algo grave pasa.
            ESP_LOGE(TAG,"Watchdog (soft) failed");
            esp_restart();
        }
    }

    // Al detenerse la tarea se liberan sus recursos.
    ESP_LOGI(TAG,"Deteniendo la tarea...");
    sensor_liberar();
    TASK_END();
}
