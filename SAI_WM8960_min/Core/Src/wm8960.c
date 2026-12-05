/*
 * wm8960.c - one-off codec setup over I2C.
 *
 * After this runs the codec free-runs: it generates BCLK/LRCLK, streams ADC samples out
 * and plays whatever arrives on DACDAT. I2C is never touched again; all audio goes
 * over the SAI (see audio.c).
 *
 * Each register write is 7-bit register address + 9-bit value, sent as two bytes:
 *   [ reg << 1 | value bit 8 ] [ value bits 7..0 ]
 */
#include "wm8960.h"

#define WRITE_RETRIES  3

typedef struct { uint8_t reg; uint16_t val; } wm8960_reg_t;

static const wm8960_reg_t init_seq[] = {
    /* --- Power up the blocks in the path --- */
    { 0x19, 0x0FE },  /* PWR1: VMID, VREF, input PGAs, ADCs, mic bias */
    { 0x1A, 0x1F8 },  /* PWR2: DACs, headphone + speaker drivers (PLL still off) */
    { 0x2F, 0x03C },  /* PWR3: input mixers, output mixers */

    /* --- Clocks: make 12.288 MHz (256 x 48 kHz) from the HAT's 24 MHz crystal ---
     * 24 MHz / 2 (prescale) x 8.192 (PLL N.K) = 98.304 MHz, / 4 (fixed) / 2 = 12.288 MHz */
    { 0x34, 0x038 },  /* PLL: fractional mode, prescale /2, N = 8 */
    { 0x35, 0x031 },  /* PLL K = 0x3126E8 (the .192 part) */
    { 0x36, 0x026 },
    { 0x37, 0x0E8 },
    { 0x1A, 0x1F9 },  /* PWR2: now turn the PLL on */
    { 0x04, 0x005 },  /* SYSCLK from PLL, /2; ADC and DicAC rate = SYSCLK / 256 = 48 kHz */
    { 0x08, 0x1C4 },  /* BCLK = SYSCLK / 4 = 3.072 MHz = 64 x fs */

    /* --- Digital audio interface --- */
    { 0x07, 0x04A },  /* master (codec drives BCLK/LRCLK), I2S format, 24-bit */
    { 0x09, 0x040 },  /* ADC uses the DAC's LRCLK: one LRCLK wire for both directions */

    /* --- Input: mic on LINPUT1 -> PGA (+12 dB) -> boost (+20 dB) -> left ADC --- */
    { 0x20, 0x128 },  /* left input path: LINPUT1 to PGA, +20 dB boost, into ADC */
    { 0x21, 0x128 },  /* right input path (nothing connected) */
    { 0x00, 0x027 },  /* left PGA +12 dB, unmuted */
    { 0x01, 0x1A7 },  /* right PGA muted (no mic there); bit 8 updates both */
    { 0x15, 0x0C3 },  /* left ADC volume 0 dB */
    { 0x16, 0x1C3 },  /* right ADC volume 0 dB; bit 8 updates both */

    /* --- Output: DAC -> output mixers -> headphones --- */
    { 0x05, 0x000 },  /* un-mute the DAC */
    { 0x0A, 0x0FF },  /* left DAC volume 0 dB */
    { 0x0B, 0x1FF },  /* right DAC volume 0 dB; bit 8 updates both */
    { 0x22, 0x100 },  /* left output mixer: left DAC in */
    { 0x25, 0x100 },  /* right output mixer: right DAC in */
    { 0x02, 0x06F },  /* headphone left -10 dB */
    { 0x03, 0x16F },  /* headphone right -10 dB; bit 8 updates both */
    { 0x28, 0x000 },  /* speaker left muted */
    { 0x29, 0x100 },  /* speaker right muted; bit 8 updates both */
    { 0x31, 0x0F7 },  /* class-D speaker outputs enabled (silent while muted) */
};

static HAL_StatusTypeDef write_reg(I2C_HandleTypeDef *hi2c, uint8_t reg, uint16_t val)
{
    uint8_t buf[2] = { (uint8_t)((reg << 1) | ((val >> 8) & 1)), (uint8_t)(val & 0xFF) };
    return HAL_I2C_Master_Transmit(hi2c, WM8960_I2C_ADDR, buf, 2, 10);
}

HAL_StatusTypeDef wm8960_init(I2C_HandleTypeDef *hi2c, int *fail_reg)
{
    HAL_StatusTypeDef st;

    *fail_reg = -1;
    st = HAL_I2C_IsDeviceReady(hi2c, WM8960_I2C_ADDR, 3, 10);
    if (st != HAL_OK) return st;

    /* Reset. The codec resets the moment it decodes this and doesn't ACK the data byte,
     * so the result is ignored. */
    (void)write_reg(hi2c, 0x0F, 0x000);
    HAL_Delay(10);

    for (uint32_t i = 0; i < sizeof(init_seq) / sizeof(init_seq[0]); i++) {
        for (int t = 0; t < WRITE_RETRIES; t++) {
            st = write_reg(hi2c, init_seq[i].reg, init_seq[i].val);
            if (st == HAL_OK) break;
            HAL_Delay(1);
        }
        if (st != HAL_OK) {
            *fail_reg = init_seq[i].reg;
            return st;
        }
    }
    return HAL_OK;
}
