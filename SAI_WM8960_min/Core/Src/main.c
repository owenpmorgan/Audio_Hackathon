/*
 * SAI_WM8960_min - the smallest STM32F446 + WM8960 mic -> headphone passthrough.
 *
 * Reading order:
 *   1. main.c     - startup sequence (this file)
 *   2. audio.c    - the real-time audio path: SAI + DMA + ping-pong buffers (the interesting part)
 *   3. wm8960.c   - one-off codec register setup over I2C
 *   4. i2c.c      - I2C bus plumbing
 *
 * HAL is used only for "infrastructure" (system clock, SysTick, I2C). The audio path in
 * audio.c is plain register code so every setting is visible.
 */
#include "stm32f4xx_hal.h"
#include "reg.h"
#include "i2c.h"
#include "wm8960.h"
#include "audio.h"
#include "eq.h"

#define CODEC_INIT_ATTEMPTS  10

/* CPU 180 MHz from the internal 16 MHz oscillator (HSI) via the main PLL.
 * Not audio-related: the audio clocks come from the codec. Also not neccessary
 * for this simple beginning, but can be useful once you get to makeing fx */
static void system_clock_init(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    osc.OscillatorType = RCC_OSCILLATORTYPE_HSI;
    osc.HSIState = RCC_HSI_ON;
    osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSI;    /* also the input to PLLSAI used in audio.c */
    osc.PLL.PLLM = 8;
    osc.PLL.PLLN = 180;
    osc.PLL.PLLP = RCC_PLLP_DIV2;
    osc.PLL.PLLQ = 2;
    osc.PLL.PLLR = 2;
    HAL_RCC_OscConfig(&osc);
    HAL_PWREx_EnableOverDrive();

    clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV4;       /* 45 MHz: I2C1 */
    clk.APB2CLKDivider = RCC_HCLK_DIV2;       /* 90 MHz: SAI1 registers */
    HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_5);
}

/* LED2 (PA5) on = codec setup failed. Nothing else uses the LED. */
static void fail(void)
{
    MODIFY_FIELD(RCC->AHB1ENR, RCC_AHB1ENR_GPIOAEN, 1);
    MODIFY_FIELD(GPIOA->MODER, GPIO_MODER_MODER5, 1);   /* output */
    MODIFY_FIELD(GPIOA->ODR, GPIO_ODR_OD5, 1);          /* on */
    while (1) { }
}

int main(void)
{
    HAL_Init();               /* SysTick 1 ms tick, needed by HAL I2C timeouts and HAL_Delay */
    system_clock_init();

    /* 1. Tell the codec what to do. Once this succeeds it is generating BCLK/LRCLK. */
    i2c_init();
    int attempt, fail_reg;
    for (attempt = 0; attempt < CODEC_INIT_ATTEMPTS; attempt++) {
        if (wm8960_init(&hi2c1, &fail_reg) == HAL_OK) break;
        i2c_reset();          /* flaky bus: clear a stuck peripheral and try again */
        HAL_Delay(10);
    }
    if (attempt == CODEC_INIT_ATTEMPTS) fail();

    /* 2. Set up the audio path and let it run. From here on everything is driven by the
     *    codec's clocks -> SAI -> DMA -> DMA2_Stream1 interrupt (see audio.c). */
    eq_init();                /* EQ coefficients: slow maths, done once before audio runs */
    audio_init();
    audio_start();

    /* 3. Nothing to do: the CPU sleeps until the next interrupt (every 2.67 ms). */
    while (1) {
        __WFI();
    }
}
