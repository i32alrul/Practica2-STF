/**********************************************************************
* FILENAME : task_comprobador.c       
*
* DESCRIPTION : 
* Tarea encargada de comprobar las discrepancias entre los tres sensores
* (comparando los bits que indica la máscara), determinar qué sensor falla
* y actualizar el estado del sistema.
*
* PUBLIC LICENSE :
* Este código es de uso público y libre de modificar bajo los términos de la
* Licencia Pública General GNU (GPL v3) o posterior. Se proporciona "tal cual",
* sin garantías de ningún tipo.
*
* AUTHOR :   Dr. Fernando Leon (fernando.leon@uco.es) University of Cordoba
******************************************************************************/

#include <time.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/ringbuf.h>

#include <esp_system.h>
#include <esp_log.h>

#include "config.h"

static const char *TAG = "STF_P1:task_comprobador";

SYSTEM_TASK(TASK_COMPROBADOR)
{
    TASK_BEGIN();
    ESP_LOGI(TAG,"Task Comprobador running");

    // 1. Recibe y desempaqueta los argumentos (los dos buffers y la máscara)
    task_comprobador_args_t* ptr_args = (task_comprobador_args_t*) TASK_ARGS;
    RingbufHandle_t* rbuf_in = ptr_args->rbuf_in;   // Viene del Sensor
    RingbufHandle_t* rbuf_out = ptr_args->rbuf_out; // Va hacia el Monitor
    // >>> NUEVO (P1-3 paso 6): máscara de bits que se comparan
    uint16_t mask = ptr_args->mask;

    size_t length;
    void *ptr_in;
    void *ptr_out;
    sensor_to_comprobador_msg_t *msg_in;
    monitor_msg_t msg_out;

    // >>> NUEVO (P1-3 paso 6)
    uint16_t a, b, c;
    bool d12, d13, d23;     // true si el par de sensores discrepa
    // >>> CORRECCIÓN: true si la lectura está fuera del rango válido
    bool f1, f2, f3;
    uint8_t n_fuera;
    uint8_t defectuoso;     // SENSOR_NINGUNO, 1, 2, 3 o SENSOR_CRITICO
    uint8_t nuevo_estado;

    // Loop
    TASK_LOOP()
    {
        // 2. Se bloquea esperando recibir las tres lecturas desde la tarea Sensor
        ptr_in = xRingbufferReceive(*rbuf_in, &length, pdMS_TO_TICKS(1000));

        if (ptr_in != NULL) 
        {
            msg_in = (sensor_to_comprobador_msg_t *) ptr_in;

            a = msg_in->temp1;
            b = msg_in->temp2;
            c = msg_in->temp3;

            // Libera el espacio del buffer de entrada
            vRingbufferReturnItem(*rbuf_in, ptr_in);

            // >>> MODIFICADO (P1-3 paso 6): comparación de sensores por pares con la máscara
            // >>> ELIMINADO: cálculo del porcentaje de desviación entre T1 y T2
            d12 = ((a ^ b) & mask) != 0;
            d13 = ((a ^ c) & mask) != 0;
            d23 = ((b ^ c) & mask) != 0;

            // >>> CORRECCIÓN: comprobación de rango de cada sensor
            f1 = (a < SENSOR_LSB_MIN) || (a > SENSOR_LSB_MAX);
            f2 = (b < SENSOR_LSB_MIN) || (b > SENSOR_LSB_MAX);
            f3 = (c < SENSOR_LSB_MIN) || (c > SENSOR_LSB_MAX);
            n_fuera = f1 + f2 + f3;

            // >>> CORRECCIÓN: primero se evalúa el rango y después las discrepancias
            if (n_fuera >= 2) {
                // Dos o tres sensores fuera de rango: fallo crítico
                defectuoso = SENSOR_CRITICO;
                nuevo_estado = ERROR;
            } else if (n_fuera == 1) {
                // Un sensor fuera de rango: es el defectuoso, siempre que los otros dos coincidan
                bool discrepan_resto = f1 ? d23 : (f2 ? d13 : d12);
                if (discrepan_resto) {
                    defectuoso = SENSOR_CRITICO;
                    nuevo_estado = ERROR;
                } else {
                    defectuoso = f1 ? 1 : (f2 ? 2 : 3);
                    nuevo_estado = DEGRADED_MODE;
                }
            } else if (!d12 && !d13 && !d23) {
                // Coinciden los tres: todo correcto
                defectuoso = SENSOR_NINGUNO;
                nuevo_estado = NORMAL_MODE;
            } else if (d12 && d13 && !d23) {
                // Discrepa el sensor 1 con los otros dos
                defectuoso = 1;
                nuevo_estado = DEGRADED_MODE;
            } else if (d12 && d23 && !d13) {
                // Discrepa el sensor 2 con los otros dos
                defectuoso = 2;
                nuevo_estado = DEGRADED_MODE;
            } else if (d13 && d23 && !d12) {
                // Discrepa el sensor 3 con los otros dos
                defectuoso = 3;
                nuevo_estado = DEGRADED_MODE;
            } else {
                // Discrepan los tres: fallo crítico
                defectuoso = SENSOR_CRITICO;
                nuevo_estado = ERROR;
            }
            // >>> FIN CORRECCIÓN

            // 3. Se informa al Monitor del diagnóstico
            msg_out.source = MSG_FROM_COMPROBADOR;
            msg_out.payload.sensor_defectuoso = defectuoso;

            if (xRingbufferSendAcquire(*rbuf_out, &ptr_out, sizeof(monitor_msg_t), pdMS_TO_TICKS(100)) == pdTRUE) 
            {
                memcpy(ptr_out, &msg_out, sizeof(monitor_msg_t));
                xRingbufferSendComplete(*rbuf_out, ptr_out);
            }
            else 
            {
                ESP_LOGW(TAG, "Buffer hacia monitor lleno");
            }

            // 4. Cambio de estado (solo si es distinto del actual)
            if (__task->system->sys_state != nuevo_estado) 
            {
                // En fallo crítico se da tiempo al Monitor a imprimir el aviso
                // antes de que main detenga las tareas
                if (nuevo_estado == ERROR) {
                    vTaskDelay(pdMS_TO_TICKS(200));
                }
                SWITCH_ST_FROM_TASK(nuevo_estado);
            }
        } 
    }
    
    ESP_LOGI(TAG,"Deteniendo la tarea ...");
    TASK_END();
}