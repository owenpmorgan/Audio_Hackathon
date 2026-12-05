#ifndef I2C_H
#define I2C_H

#include "stm32f4xx_hal.h"

/* I2C1 (SDA PB7, SCL PB8), 10 kHz while running on internal pull-ups */
extern I2C_HandleTypeDef hi2c1;

void i2c_init(void);

/* De-init and re-init I2C1 to clear a stuck peripheral after a failed transfer */
void i2c_reset(void);

#endif /* I2C_H */
