/**
 * @file esp_bme680.c
 * @brief BME680 environmental sensor implementation and data acquisition
 * 
 * @details This file implements the complete BME680 sensor driver for the ESP32 platform.
 * It handles sensor initialization, configuration of measurement modes, heater settings,
 * oversample rates, and filtering. The module provides data acquisition with thread-safe
 * access via FreeRTOS semaphore. It also implements the air quality index (IAQ) calculation
 * algorithm that combines humidity and gas resistance readings into a composite score.
 * 
 * Key features:
 * - Sensor initialization and configuration management
 * - Forced mode operation for periodic data sampling
 * - Temperature, pressure, humidity, and gas resistance measurement
 * - Gas sensor heater control and timing management
 * - IAQ calculation based on gas resistance and humidity reference levels
 * - Mutex-protected global sensor data for FreeRTOS task safety
 * 
 * @author Matthew Buchkowski
 * @date January 2026
 * @version 1.0
 */
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_bme_errors.h"
#include "esp_bme_i2c.h"
#include "esp_bme680.h"




static const char* tag = "esp_bme680.c";

struct bme_sensor sensor;
bool valid_data = false;
SemaphoreHandle_t sensor_data_mutex;


//Note: BME_SAMPLE_MODE can only be FORCED or SEQUENTIAL. All other modes are not supported at the moment. 
#define BME_SAMPLE_MODE BME68X_FORCED_MODE      //Sample mode for BME sensor
#define BME_TEMP_SR     BME68X_OS_2X            //Oversample rate for Temperature
#define BME_PRES_SR     BME68X_OS_16X           //Oversample rate for Pressure
#define BME_HUM_SR      BME68X_OS_1X            //Oversample rate for Humidity
#define BME_FILTER      BME68X_FILTER_SIZE_15   //IIR filter profile
#define BME_ODR         BME68X_ODR_NONE         //Standby time
#define BME_HEATER_EN   BME68X_ENABLE_HEATER   //Enable/Disable Heater

#define DELAY_FACTOR 1        //units of sec

// #define PRINT_SENSOR_DATA 
// #define BME68X_USE_FPU

#if BME_SAMPLE_MODE == BME68X_SEQUENTIAL_MODE
/* Heater temperature in degree Celsius */
uint16_t temp_prof[10] = { 200, 240, 280, 320, 360, 360, 320, 280, 240, 200 };

/* Heating duration in milliseconds */
uint16_t dur_prof[10] = { 100, 100, 100, 100, 100, 100, 100, 100, 100, 100 };

#elif BME_SAMPLE_MODE == BME68X_FORCED_MODE
/* Heater temperature in degrees Celsius */
uint16_t temp_prof = 300;
/* Heating duration in milliseconds */
uint16_t dur_prof = 100;
#endif

/*============================PRIVATE API's==============================*/

static void configHeater(struct bme68x_heatr_conf *heatr_conf, struct bme68x_dev *dev);
static void configBME(struct bme68x_conf* conf, struct bme68x_dev *dev);
static void configureBme680Sensor(void);
static void user_delay_us(uint32_t period, void *intf_ptr);
static void setupBmeI2C(struct bme68x_dev* setupBme);
float calculate_iaq(float gas_resistance, float humidity);



float calculate_iaq(float gas_resistance, float humidity) {
    const float GAS_BASELINE = 806516.0f;
    const float HUM_REFERENCE = 40.0f; // Ideal humidity 40%

    float hum_score, gas_score;

    // 1. Calculate Humidity Score (Weight: 25%)
    // If hum is 40%, score is 25. If 0% or 100%, score is 0.
    if (humidity >= HUM_REFERENCE) {
        hum_score = (100.0f - humidity) / (100.0f - HUM_REFERENCE) * 25.0f;
    } else {
        hum_score = (humidity / HUM_REFERENCE) * 25.0f;
    }

    // 2. Calculate Gas Score (Weight: 75%)
    // If resistance is >= Baseline, score is 75.
    // As resistance drops (pollution increases), score drops.
    gas_score = (gas_resistance / GAS_BASELINE) * 75.0f;

    // 3. Combine and Clamp
    float total_score = hum_score + gas_score;

    if (total_score > 100.0f) total_score = 100.0f;
    if (total_score < 0.0f)   total_score = 0.0f;

    return total_score;
}

/**
 * @brief Configure the heater settings for the BME680 sensor
 *
 */
static void configHeater(struct bme68x_heatr_conf *heatr_conf, struct bme68x_dev *dev)
{
    int8_t rslt;
    heatr_conf->enable = BME_HEATER_EN;

#if BME_SAMPLE_MODE == BME68X_SEQUENTIAL_MODE
    heatr_conf->heatr_temp_prof = temp_prof;
    heatr_conf->heatr_dur_prof = dur_prof;
    heatr_conf->profile_len = 10;
#elif BME_SAMPLE_MODE == BME68X_FORCED_MODE
    heatr_conf->heatr_temp = temp_prof;
    heatr_conf->heatr_dur = dur_prof;
    heatr_conf->profile_len = 0x00;
#endif




    rslt = bme68x_set_heatr_conf(BME_SAMPLE_MODE, heatr_conf, dev);
    bme68x_check_rslt("bme68x_set_heatr_conf", rslt);
}

/**
 * @brief Configure the BME680 Sensor with desired settings
 *
 */
static void configBME(struct bme68x_conf* conf, struct bme68x_dev *dev)
{
    int8_t rslt;
    conf->os_temp    = BME_TEMP_SR;
    conf->os_pres    = BME_PRES_SR;
    conf->os_hum     = BME_HUM_SR;
    conf->filter     = BME_FILTER;
    conf->odr        = BME_ODR;

    rslt = bme68x_set_conf(conf, dev);
    bme68x_check_rslt("bme68x_set_conf", rslt);

    configHeater(&sensor.heatr, &sensor.dev);

    rslt = bme68x_set_op_mode(BME_SAMPLE_MODE, dev);
    bme68x_check_rslt("bme68x_set_op_mode", rslt);
}


/**
 * @brief Configure the BME680 Sensor. Includes bme structure and setting up heater parameters
 * 
 */
static void configureBme680Sensor(void)
{
    
    setupBmeI2C(&sensor.dev); //We are using I2C for comms


    int8_t rslt = bme68x_init(&sensor.dev);
    bme68x_check_rslt("bme68x_init", rslt);
    
    
    rslt = bme68x_get_conf(&sensor.conf, &sensor.dev);
    bme68x_check_rslt("bme68x_get_conf", rslt);

    configBME(&sensor.conf, &sensor.dev);
}


/** @brief user defined function for a us delay. 
 * @param period period of time to delay in us
 * @param int_ptr void pointer to extra information
 * 
 * @return void
*/
static void user_delay_us(uint32_t period, void *intf_ptr)
{
    (void)intf_ptr;
    uint32_t ticks = pdMS_TO_TICKS(period / 1000);

    if ((ticks == 0) && (period > 0)) ticks = 1;
    vTaskDelay(ticks);
}

/**
 * @brief Setup I2C communication with the BME680 sensor
 * 
 * @param setupBme
 * @param intf
 */
static void setupBmeI2C(struct bme68x_dev* setupBme)
{
    setupBme->intf = BME68X_I2C_INTF;
    setupBme->read = bme68x_i2c_read;
    setupBme->write = bme68x_i2c_write;
    setupBme->delay_us = user_delay_us;
    setupBme->amb_temp = 25;
}

/*======================================================================*/


/*============================PUBLIC API's==============================*/

/**
 * @brief Query data from the BME sensor. 
 * @details Function handles the data acquisiton differently depending on whether or not we are in forced mode.
 * Data acquistion is started by setting the op mode, if in forced. This is not necessary in rolling sampling mode
 * as the data is continously polled. We then acquire the appropriate delay until we can query the next data point. 
 * After the delay we confidently gather data from the sensor and pass into a helper function for calculating 
 * the values in a easy to interpret format. 
 * 
 * @param bme_data 
 */
void measureBME680Data()
{
    int8_t rslt;
    uint8_t n_fields = 1;
#if BME_SAMPLE_MODE == BME68X_FORCED_MODE
    n_fields = 0;
    rslt = bme68x_set_op_mode(BME_SAMPLE_MODE, &sensor.dev);
    bme68x_check_rslt("bme68x_set_op_mode", rslt);
#endif

    struct bme68x_data data;


    uint32_t del_period = bme68x_get_meas_dur(BME_SAMPLE_MODE, &sensor.conf, &sensor.dev);
    sensor.dev.delay_us( (del_period * DELAY_FACTOR) , sensor.dev.intf_ptr);

    rslt = bme68x_get_data(BME_SAMPLE_MODE, &data, &n_fields, &sensor.dev);
    bme68x_check_rslt("bme68x_get_data", rslt);

    if (rslt != BME68X_OK || n_fields == 0) return;

    float iaq = calculate_iaq(data.gas_resistance, data.humidity / 1000.0f);


    if (xSemaphoreTake(sensor_data_mutex, pdMS_TO_TICKS(10)) == pdTRUE)
    {
        sensor.sensor_data.bme_results = data;
        sensor.sensor_data.iaq = iaq;
        xSemaphoreGive(sensor_data_mutex);
    }


#ifdef PRINT_SENSOR_DATA
    if(rslt == BME68X_OK) {
#ifdef BME68X_USE_FPU
        printf("%lu, %.2f, %.2f, %.2f, %.2f, 0x%x\n",
            sensor->sensor_data.bme_results.temperature,
            sensor->sensor_data.bme_results.pressure,
            sensor->sensor_data.bme_results.humidity,
            sensor->sensor_data.bme_results.gas_resistance,
            sensor->sensor_data.bme_results.status,
            sensor->sensor_data.bme_results.gas_index);
#else
        printf("Temperature (C): %d | Pressure (Pa): %lu | Humidity (%%): %lu\n",
            (sensor->sensor_data.bme_results.temperature / 100),
            (long unsigned int)(sensor->sensor_data.bme_results.pressure),
            (long unsigned int)(sensor->sensor_data.bme_results.humidity / 1000)
        );
#endif
    }
#endif

}


/**
 * @brief Initialize the BME680 Sensor, including creating the sensor data mutex
 *
 */
void initializeBME680(void)
{
    ESP_LOGI(tag, "Creating sensor data mutex");
    sensor_data_mutex = xSemaphoreCreateMutex();
    if(!sensor_data_mutex)
    {
        ESP_LOGE(tag, "Failed to create sensor data mutex");
        return;
    }

    configureBme680Sensor();
}



