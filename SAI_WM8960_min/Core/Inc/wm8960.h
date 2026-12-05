#ifndef WM8960_H
#define WM8960_H

#include "stm32f4xx_hal.h"

#define WM8960_I2C_ADDR  (0x1A << 1)

/* Configure the codec as I2S clock master: 48 kHz, 24-bit I2S, mic (left input) -> ADC,
 * DAC -> headphones. Speakers stay muted (the mic sits right next to them).
 * On failure *fail_reg is the register that wasn't acknowledged (-1 = no ACK to address). */
HAL_StatusTypeDef wm8960_init(I2C_HandleTypeDef *hi2c, int *fail_reg);

#endif /* WM8960_H */
