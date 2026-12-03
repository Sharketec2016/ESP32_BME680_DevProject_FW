/**
 * @file esp_bme680.h
 * @brief BME680 environmental sensor interface and configuration
 * 
 * @details This header defines the interface for the Bosch BME680 sensor, which measures
 * temperature, pressure, humidity, and gas resistance. It includes sensor configuration
 * macros for sampling modes, oversample rates, filtering, and heater settings. The module
 * provides functions for sensor initialization, data acquisition, and air quality index (IAQ)
 * calculation. All sensor data access is protected by a mutex for thread-safe FreeRTOS
 * integration.
 * 
 * Sensor configurations:
 * - Sample mode: Forced mode for periodic measurements
 * - Temperature/Pressure/Humidity oversampling: Configurable rates
 * - IIR filtering: 15-coefficient filter for noise reduction
 * - Heater: Gas sensor heating for improved accuracy
 * 
 * @author Matthew Buchkowski
 * @date January 2026
 * @version 1.0
 */

#ifndef __ESP_BME680_H__
#define __ESP_BME680_H__

#include "bme68x.h"


typedef struct bme_sensor_data {
    struct bme68x_data bme_results;
    float iaq;
}bme_sensor_data_t;

typedef struct bme_sensor
{
    struct bme68x_dev dev;
    struct bme68x_conf conf;
    struct bme68x_heatr_conf heatr;
    struct bme_sensor_data sensor_data;
}bme_sensor_t;



extern struct bme_sensor sensor;
extern bool valid_data;


void measureBME680Data();
void initializeBME680(void);




#endif /* __ESP_BME680_H__ */