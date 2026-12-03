#ifndef __ESP_BME_I2C_H
#define __ESP_BME_I2C_H

int8_t bme68x_i2c_read(uint8_t, uint8_t*, uint32_t, void*);
int8_t bme68x_i2c_write(uint8_t, const uint8_t*, uint32_t, void*);
void initialize_i2c(void);

#endif
