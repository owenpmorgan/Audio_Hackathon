/*
 * stm32_bench_glue.c - run the dvx benchmark on a Nucleo-F446RE.
 *
 * CubeMX/CubeIDE setup:
 *   - Board: NUCLEO-F446RE, SYSCLK 180 MHz (HSE bypass 8 MHz from ST-Link, PLL)
 *   - USART2 (PA2/PA3, ST-Link virtual COM port), 115200 8N1
 *   - Add firmware/dvx/*.c|h and firmware/bench/*.c|h to the project
 *   - Project settings: -O2 (or -O3), FPU fpv4-sp-d16 hard-float (CubeIDE default
 *     for F4), link with libm
 *   - In main.c, USER CODE BEGIN 2:   dvx_bench_main();
 */
#include "main.h"          /* CubeMX-generated: pulls in stm32f4xx_hal.h */
#include "dvx_bench.h"
#include <string.h>

extern UART_HandleTypeDef huart2;

static void uart_print(const char *s)
{
    HAL_UART_Transmit(&huart2, (uint8_t *)s, (uint16_t)strlen(s), HAL_MAX_DELAY);
    HAL_UART_Transmit(&huart2, (uint8_t *)"\r\n", 2, HAL_MAX_DELAY);
}

static uint32_t dwt_cycles(void) { return DWT->CYCCNT; }

void dvx_bench_main(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;   /* enable DWT cycle counter */
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    dvx_bench_run(uart_print, dwt_cycles, HAL_RCC_GetHCLKFreq(), 48000);
}
