#ifndef __ESP32_WEB_SERVER_H
#define __ESP32_WEB_SERVER_H


extern SemaphoreHandle_t sensor_data_mutex;

void wifi_init_softap(void);
void startup_webserver(void);
void init_nvs(void);

#endif //__ESP32_WEB_SERVER_H
