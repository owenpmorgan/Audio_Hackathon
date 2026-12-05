/*
 * audio.c - the whole real-time audio path, written at register level.
 *
 * ============================================================================================
 *  THE BIG PICTURE
 * ============================================================================================
 *
 *  The WM8960 codec is the I2S clock MASTER. It makes BCLK (3.072 MHz) and LRCLK (48 kHz)
 *  from its own crystal. The STM32 is a SLAVE: it never makes an audio clock, it just
 *  shifts bits in and out on the codec's edges. So the codec decides when every sample
 *  happens, and the STM32's only job is to keep up.
 *
 *            codec ADC                                              codec DAC
 *               |  ADCDAT (PC1)                                         ^  DACDAT (PA9)
 *               v                                                       |
 *        +-------------+   DMA2 Stream1   +--------+  copy  +--------+  DMA2 Stream4   +-------------+
 *        | SAI1 block A|----------------->| rx_buf |------->| tx_buf |---------------->| SAI1 block B|
 *        | slave RX    |  (no CPU)        | [2][N] |  (CPU, | [2][N] |  (no CPU)       | slave TX    |
 *        | synchronous |                  +--------+  in IRQ)+--------+                 | async: owns |
 *        +-------------+                                                                | SCK + FS    |
 *               ^ uses block B's clocks internally                                      +-------------+
 *               |                                                                          ^     ^
 *               +------------------------------------------------------------------------- BCLK  LRCLK
 *                                                                                         (PB12) (PB9)
 *
 *  1. SAI: each block (A and B) is its own shift register + FIFO + frame counter. It knows
 *     nothing about buffers; it just asks for "next word" (TX) or offers "a word arrived" (RX).
 *
 *     Inside one block (block B, transmitting, shown):
 *
 *        DMA --> DR --> FIFO, 8 entries x 32 bits --> shift register --> SD pin (PA9)
 *                       (one entry = one sample,       (shifts 1 bit per
 *                        24 bits right-aligned)          BCLK edge)
 *        |<---- STM32 clock domain ---->|<----------- codec's BCLK domain ------------->|
 *
 *     - FIFO: 8 entries, each holding ONE SAMPLE (one slot), not one frame. Here a sample
 *       is 24 bits sitting in the low bits of a 32-bit entry. 8 samples = 4 stereo frames
 *       = 83 us of slack: the DMA can be held off that long before the FIFO runs dry (TX
 *       underrun) or overflows (RX overrun). The FIFO is also where the two clock worlds
 *       meet: the DMA side runs on the STM32's bus clock, the pin side on the codec's BCLK.
 *       (Like an async FIFO in HDL.)
 *
 *     - Frame and slots: a frame is one LRCLK period, 64 BCLKs here. It's divided into
 *       slots; we configure 2 slots of 32 bits (slot 0 = left, slot 1 = right). The SAI
 *       can do up to 16 slots per frame (TDM, e.g. 8-channel codecs on one data line);
 *       standard I2S is always 2, with LRCLK's level saying which channel is on the wire.
 *
 *     - Per slot, all timed by BCLK (3.072 MHz, one bit per edge pair):
 *         TX: at the slot start the next FIFO entry is loaded into the shift register,
 *             then shifted out MSB first, one bit per BCLK, changing on the FALLING edge
 *             so the codec can sample it cleanly on the RISING edge. After 24 data bits
 *             the remaining 8 bits of the 32-bit slot are padding (sent as 0).
 *         RX: the codec drives ADCDAT on its falling edge; the SAI samples PC1 on the
 *             RISING edge, collecting 24 bits MSB first. At the end of the slot the 24-bit
 *             sample drops into the FIFO, right-aligned (top 8 bits 0).
 *       LRCLK (48 kHz) only marks where frames and slots start; BCLK clocks every bit.
 *
 *     - DMA requests: TX requests words to keep its FIFO topped up, RX requests whenever its
 *       FIFO holds a word (the FTH field sets how full/empty "topped up" means). With
 *       2 slots x 48 kHz that's 96,000 words/s per direction, one every 10.4 us on average.
 *
 *  2. DMA: one stream per direction, each moving one 32-bit word per SAI request, no CPU.
 *     Stream1 copies block A's DR into rx_buf[0], rx_buf[1], ... and Stream4 copies
 *     tx_buf[0], tx_buf[1], ... into block B's DR. In CIRCULAR mode, after the last word
 *     (index 511) each stream wraps back to index 0 and carries on forever.
 *
 *  3. TWO SEPARATE BUFFERS, EACH TREATED AS TWO HALVES. rx_buf and tx_buf are different
 *     arrays of 512 words (256 stereo frames). Each is split into half 0 (words 0-255)
 *     and half 1 (words 256-511). Both use the same layout, so "half 0" means the same
 *     index range in either array, but they're different memory.
 *
 *     The RX stream raises two interrupts per lap of rx_buf:
 *       HT (half transfer):     it has just written rx_buf[255]: rx half 0 is complete,
 *                               and the DMA is now writing rx half 1.
 *       TC (transfer complete): it has just written rx_buf[511]: rx half 1 is complete,
 *                               and the DMA has wrapped to rx half 0.
 *     On HT the CPU processes rx half 0 into tx half 0; on TC, rx half 1 into tx half 1.
 *     The DMA is always filling the OTHER rx half, so the CPU and DMA never touch the same
 *     rx words at once. That's ping-pong (double) buffering.
 *
 *  4. BUT IS tx half 0 FREE AT HT? The rx side is clearly safe: the RX DMA has just moved
 *     on to rx half 1. The worry is the tx side: if the TX DMA were still reading words
 *     out of tx half 0, the CPU would be overwriting samples that haven't been sent yet.
 *     It isn't, because the two streams move together. Both SAI blocks run off the same
 *     BCLK/LRCLK and were enabled to start on the same frame, so frame n goes out on PA9
 *     during the same 20.8 us that frame n comes in on PC1. Each DMA stream is offset
 *     from the wire only by its FIFO:
 *       - RX DMA is slightly BEHIND the wire: a sample reaches rx_buf only after all 24 of
 *         its bits have been shifted in and it has passed through the RX FIFO.
 *       - TX DMA is slightly AHEAD of the wire: a sample must already be in the TX FIFO
 *         before its slot starts (the DMA can't fetch from RAM in the 326 ns before the
 *         first bit is due). When the SAI is enabled, its TX FIFO immediately pre-fills from
 *         tx_buf[0], [1], ..., and the DMA then refills it as samples leave. So the TX DMA
 *         reads each word a few samples (at most the 8-entry FIFO) before it's sent. This
 *         is the STM32 SAI's FIFO at work, nothing to do with the codec.
 *     At HT the RX DMA has just written word 255, so frame 127 has just finished on the
 *     wire, and the TX DMA has already read a few words past 255, into tx half 1. No word
 *     in tx half 0 will be read again until the TX stream wraps, so the CPU can overwrite it.
 *     See it for yourself: pause in the debugger; each stream's current index is
 *     512 - NDTR (DMA2_Stream1->NDTR for RX, DMA2_Stream4->NDTR for TX). The difference is
 *     the combined FIFO offset.
 *
 *  5. WHY MILLISECONDS WHEN A FRAME IS 20.8 us. The SAI and DMA handle every sample one at
 *     a time (a frame every 20.8 us, a DMA transfer every 10.4 us) with no CPU involvement.
 *     The CPU is woken only once per HALF_FRAMES = 128 frames: 128 x 20.8 us = 2.67 ms.
 *     Batching is a choice. Each interrupt costs entry/exit overhead, and many algorithms
 *     (block FIRs, FFTs) prefer a block of samples. The price is latency. HALF_FRAMES sets
 *     the trade-off: at 1 you'd get an interrupt every 20.8 us and almost no buffering latency.
 *
 *  6. THE DEADLINE. After HT, the CPU must finish writing tx half 0 before the TX stream
 *     wraps round to tx_buf[0]. That's one half of time later (2.67 ms), minus the TX FIFO's
 *     lead of a few samples. Miss it and the DAC plays old or half-written samples (clicks).
 *     That's what "real time" means here: not "fast", but "always done before the deadline".
 *
 *  7. LATENCY. A frame arriving in rx_buf at position f (0-255) is written to tx_buf at the
 *     same position f, and the TX stream next reaches position f exactly one lap (256
 *     frames) later. So every sample is delayed by one full buffer: 256 / 48 kHz = 5.33 ms,
 *     the same for every sample. (During the first lap after start-up, TX plays the
 *     zeroes tx_buf started with: 5.33 ms of silence.)
 *
 *  Each sample is 24 bits, right-aligned in a 32-bit word (the SAI fills the low 24 bits).
 *  Words alternate L, R, L, R, ... because the SAI moves slot 0 (left) then slot 1 (right).
 */

#include "audio.h"
#include "reg.h"
#include "fx.h"
#include "eq.h"
#include "specgate.h"

/* ============================================================================================
 *  BUFFERS
 * ============================================================================================ */

#define HALF_FRAMES   128                   /* stereo frames per half: 128 / 48 kHz = 2.67 ms */
#define HALF_SAMPLES  (HALF_FRAMES * 2)     /* 256 samples per half (L + R per frame); each sample is one int32_t array entry */
#define BUF_SAMPLES   (HALF_SAMPLES * 2)    /* 512 samples per buffer: two halves, ping + pong */

static int32_t rx_buf[BUF_SAMPLES];         /* filled by DMA from the ADC */
static int32_t tx_buf[BUF_SAMPLES];         /* emptied by DMA to the DAC */

/* ============================================================================================
 *  PROCESSING: the only part that runs on the CPU, once per half-buffer
 * ============================================================================================ */

/* The SAI gives 24-bit signed samples right-aligned in 32-bit words, with the top 8 bits
 * zero (so -1 arrives as 0x00FFFFFF). Effects want real signed numbers, as float -1 .. +1. */
static inline float s24_to_float(int32_t word)
{
    int32_t s = (int32_t)((uint32_t)word << 8) >> 8;  /* sign-extend: bit 23 copied into 31..24 */
    return (float)s * (1.0f / 8388608.0f);            /* 2^23 = full scale */
}

/* Back again. Clip first: a value past full scale would otherwise wrap to the opposite
 * extreme (a loud crack). The SAI only sends the low 24 bits, so the sign bits on top of a
 * negative result don't matter. */
static inline int32_t float_to_s24(float x)
{
    if (x >  1.0f) x =  1.0f;
    if (x < -1.0f) x = -1.0f;
    return (int32_t)(x * 8388607.0f);
}

/* Example: the simple 3-knob spectral gate (specgate.c), after Andrew Reeman's Spectral Gate.
 * The knobs are globals so you can add them to the debugger's Live Expressions view and
 * change them while it plays. Use this OR fx_specgate in the chain, not both: they share
 * the same memory. For his exact sound set SG_N 2048 / SG_HOP 512 in specgate.h. */
float gate_cutoff  = 0.6f;   /* 0 .. 1: threshold. Higher = fewer bins pass (0.6 = about -44 dB) */
float gate_balance = 0.7f;   /* 0 .. 1: 1 = strong bins only (gate, +9.5 dB), 0 = weak only (fizz),
                                0.7 = strong bins at about unity */
float gate_tilt    = 0.5f;   /* 0 .. 1: 0.5 = flat, 1 = highs must be louder to pass, 0 = lows */

static float simple_gate_example(float x)
{
    return fx_specgate_simple(x, gate_cutoff, gate_balance, gate_tilt);
}

/* Called from the RX DMA interrupt with the half the DMA has just finished.
 * `in` and `out` each hold `frames` stereo frames: in[0] = L, in[1] = R, in[2] = L, ...
 * Anything you add here (filters, effects) must finish well inside the 2.67 ms deadline:
 * 128 frames in 2.67 ms at 180 MHz = about 3750 CPU cycles per frame. */
static void audio_process(const int32_t *in, int32_t *out, int frames)
{
    for (int f = 0; f < frames; f++) {
        float x = s24_to_float(in[2 * f]);   /* left slot: the HAT's one mic is on the left input */

        // Effect chain (fx.c). Uncomment, reorder and tweak, like a pedalboard.
        // With every line commented oither one FFT every 128-sample block, which is roughly 40% CPU but keeps the hop matched to the DMA blocks, or aut this is a plain passthrough.
//        x = fx_eq(x);                         // EQ:         bands set in eq_init() (eq.c)
//        x = fx_specgate(x, &sg_warble);       // spectral gate: bubbly/watery, knobs in specgate.c
//        x = simple_gate_example(x);           // simple spectral gate: cutoff, balance, tilt (above)
//        x = fx_gain(x, 2.0f);                 // gain:       2.0 = +6 dB
//        x = fx_softclip(x, 4.0f);             // distortion: drive
//        x = fx_wah(x, 2000.0f, 4.0f, 2.0f);   // wah:        top cutoff Hz, resonance, sweep Hz
//        x = fx_chorus(x, 2.0f);               // chorus:     depth ms
        x = fx_tremolo(x, 6.0f, 0.5f);        // tremolo:    rate Hz, depth
        x = fx_echo(x, 0.3f, 0.4f);           // echo:       time s, feedback

        int32_t y = float_to_s24(x);
        out[2 * f]     = y;                  /* to left output */
        out[2 * f + 1] = y;                  /* and right output */
    }
}

/* ============================================================================================
 *  CLOCKS: bus clocks for the peripherals, plus the SAI's own kernel clock
 * ============================================================================================ */

static void clocks_init(void)
{
    /* Bus clocks: without these the peripheral's registers don't even respond. */
    MODIFY_FIELD(RCC->AHB1ENR, RCC_AHB1ENR_GPIOAEN, 1);     /* PA9  */
    MODIFY_FIELD(RCC->AHB1ENR, RCC_AHB1ENR_GPIOBEN, 1);     /* PB9, PB12 */
    MODIFY_FIELD(RCC->AHB1ENR, RCC_AHB1ENR_GPIOCEN, 1);     /* PC1 */
    MODIFY_FIELD(RCC->AHB1ENR, RCC_AHB1ENR_DMA2EN, 1);      /* SAI1 requests are only on DMA2 */
    MODIFY_FIELD(RCC->APB2ENR, RCC_APB2ENR_SAI1EN, 1);
    (void)RCC->APB2ENR;   /* read back: gives the clock time to start before the first access */

    /* SAI kernel clock. Even as a slave the SAI's internal logic needs its own clock to
     * sample BCLK/LRCLK and run the FIFOs. Its exact frequency doesn't matter here (the
     * codec sets the audio rate), it just has to be comfortably faster than BCLK.
     * PLLSAI input = main PLL source (HSI, 16 MHz):
     *   16 MHz / M(16) = 1 MHz  x N(192) = 192 MHz VCO  / Q(2) = 96 MHz  / DIVQ(1) = 96 MHz */
    MODIFY_FIELD(RCC->PLLSAICFGR, RCC_PLLSAICFGR_PLLSAIM, 16);
    MODIFY_FIELD(RCC->PLLSAICFGR, RCC_PLLSAICFGR_PLLSAIN, 192);
    MODIFY_FIELD(RCC->PLLSAICFGR, RCC_PLLSAICFGR_PLLSAIQ, 2);
    MODIFY_FIELD(RCC->DCKCFGR, RCC_DCKCFGR_PLLSAIDIVQ, 0);  /* 0 = divide by 1 */
    MODIFY_FIELD(RCC->DCKCFGR, RCC_DCKCFGR_SAI1SRC, 0);     /* 0 = SAI1 clocked from PLLSAI_Q */
    MODIFY_FIELD(RCC->CR, RCC_CR_PLLSAION, 1);
    while (!(RCC->CR & RCC_CR_PLLSAIRDY_Msk)) { }           /* wait for the PLL to lock */
}

/* ============================================================================================
 *  PINS: hand the four audio pins to SAI1 (alternate function 6)
 * ============================================================================================ */

static void gpio_init(void)
{
    /* MODER: 2 = alternate function. AFR: which alternate function, AF6 = SAI1.
     * AFR[0] (AFRL) covers pins 0-7, AFR[1] (AFRH) covers pins 8-15. */

    /* PB12 <- BCLK from the codec (SAI1_SCK_B) */
    MODIFY_FIELD(GPIOB->MODER, GPIO_MODER_MODER12, 2);
    MODIFY_FIELD(GPIOB->AFR[1], GPIO_AFRH_AFSEL12, 6);

    /* PB9 <- LRCLK from the codec (SAI1_FS_B) */
    MODIFY_FIELD(GPIOB->MODER, GPIO_MODER_MODER9, 2);
    MODIFY_FIELD(GPIOB->AFR[1], GPIO_AFRH_AFSEL9, 6);

    /* PA9 -> DACDAT to the codec (SAI1_SD_B) */
    MODIFY_FIELD(GPIOA->MODER, GPIO_MODER_MODER9, 2);
    MODIFY_FIELD(GPIOA->AFR[1], GPIO_AFRH_AFSEL9, 6);

    /* PC1 <- ADCDAT from the codec (SAI1_SD_A) */
    MODIFY_FIELD(GPIOC->MODER, GPIO_MODER_MODER1, 2);
    MODIFY_FIELD(GPIOC->AFR[0], GPIO_AFRL_AFSEL1, 6);
}

/* ============================================================================================
 *  SAI: describe the I2S frame so the SAI knows where each bit belongs
 * ============================================================================================
 *
 *  One I2S frame as the codec sends it (BCLK = 64 x fs):
 *
 *  BCLK   |0|1 ........... 24|25 .. 31|32|33 .......... 56|57 .. 63|
 *  LRCLK  |____ low: LEFT slot _______|^^^^ high: RIGHT slot ^^^^^^|
 *  SD     |x| 24 data bits,  | padding|x| 24 data bits,  | padding|
 *           ^ MSB first      |        | ^ MSB first     |
 *           1-bit delay: I2S puts the MSB one BCLK after LRCLK changes
 *
 *  Both blocks get the same frame description; only MODE and SYNCEN differ.
 */

#define SAI_MODE_SLAVE_TX   2u
#define SAI_MODE_SLAVE_RX   3u
#define SAI_SYNC_ASYNC      0u   /* uses its own SCK/FS pins */
#define SAI_SYNC_INTERNAL   1u   /* uses the other block's SCK/FS (same SAI) */

static void sai_block_init(SAI_Block_TypeDef *blk, uint32_t mode, uint32_t sync)
{
    /* Settings only take effect while the block is disabled (SAIEN = 0, as after reset). */

    /* --- CR1: role and data format --- */
    MODIFY_FIELD(blk->CR1, SAI_xCR1_MODE, mode);       /* slave TX or slave RX */
    MODIFY_FIELD(blk->CR1, SAI_xCR1_PRTCFG, 0);        /* free protocol: we describe I2S ourselves below */
    MODIFY_FIELD(blk->CR1, SAI_xCR1_DS, 6);            /* data size: 6 = 24 bits */
    MODIFY_FIELD(blk->CR1, SAI_xCR1_LSBFIRST, 0);      /* MSB first, as I2S requires */
    MODIFY_FIELD(blk->CR1, SAI_xCR1_CKSTR, 1);         /* drive data on BCLK falling edge, sample on rising */
    MODIFY_FIELD(blk->CR1, SAI_xCR1_SYNCEN, sync);     /* async (own clock pins) or synced to the other block */
    MODIFY_FIELD(blk->CR1, SAI_xCR1_MONO, 0);          /* stereo: two slots carry different data */
    MODIFY_FIELD(blk->CR1, SAI_xCR1_OUTDRIV, 0);       /* drive SD only while enabled */

    /* --- CR2: FIFO --- */
    MODIFY_FIELD(blk->CR2, SAI_xCR2_FTH, 0);           /* FIFO threshold: request DMA as soon as there's room / data */
    MODIFY_FIELD(blk->CR2, SAI_xCR2_TRIS, 0);          /* don't tri-state SD in inactive slots */

    /* --- FRCR: frame = one LRCLK period --- */
    MODIFY_FIELD(blk->FRCR, SAI_xFRCR_FRL, 64 - 1);    /* frame is 64 BCLKs long */
    MODIFY_FIELD(blk->FRCR, SAI_xFRCR_FSALL, 32 - 1);  /* LRCLK stays in one state for 32 BCLKs (one channel) */
    MODIFY_FIELD(blk->FRCR, SAI_xFRCR_FSDEF, 1);       /* LRCLK level means left/right, not just "start of frame" */
    MODIFY_FIELD(blk->FRCR, SAI_xFRCR_FSPOL, 0);       /* frame starts on LRCLK falling: low = left */
    MODIFY_FIELD(blk->FRCR, SAI_xFRCR_FSOFF, 1);       /* LRCLK changes one bit BEFORE the MSB: the I2S 1-bit delay */

    /* --- SLOTR: slots within the frame --- */
    MODIFY_FIELD(blk->SLOTR, SAI_xSLOTR_FBOFF, 0);     /* data starts at the first bit of the slot */
    MODIFY_FIELD(blk->SLOTR, SAI_xSLOTR_SLOTSZ, 2);    /* slot size: 2 = 32 bits (24 data + 8 padding) */
    MODIFY_FIELD(blk->SLOTR, SAI_xSLOTR_NBSLOT, 2 - 1);/* two slots: left, right */
    MODIFY_FIELD(blk->SLOTR, SAI_xSLOTR_SLOTEN, 0x3);  /* both slots active */
}

/* ============================================================================================
 *  DMA: one stream per direction, circular, one 32-bit word per SAI request
 * ============================================================================================
 *
 *  Stream/channel pairs are fixed by the chip's DMA request table (RM0390, DMA2 mapping):
 *    SAI1_A -> DMA2 Stream1 Channel0      SAI1_B -> DMA2 Stream4 Channel1
 */

#define DMA_DIR_PERIPH_TO_MEM  0u
#define DMA_DIR_MEM_TO_PERIPH  1u
#define DMA_SIZE_WORD          2u    /* 32 bits */
#define DMA_PRIO_VERY_HIGH     3u

static void dma_stream_init(DMA_Stream_TypeDef *s, uint32_t channel, uint32_t dir,
                            volatile uint32_t *periph, int32_t *mem, uint32_t words)
{
    /* A stream can only be configured while disabled. */
    MODIFY_FIELD(s->CR, DMA_SxCR_EN, 0);
    while (s->CR & DMA_SxCR_EN_Msk) { }

    /* Whole-register writes: these hold an address or a count, not bit-fields. */
    s->PAR  = (uint32_t)periph;       /* peripheral end: the SAI data register */
    s->M0AR = (uint32_t)mem;          /* memory end: start of our buffer */
    s->NDTR = words;                  /* transfers before wrapping (circular) */

    MODIFY_FIELD(s->CR, DMA_SxCR_CHSEL, channel);      /* which request line drives this stream */
    MODIFY_FIELD(s->CR, DMA_SxCR_DIR, dir);
    MODIFY_FIELD(s->CR, DMA_SxCR_PINC, 0);             /* SAI DR is one fixed address */
    MODIFY_FIELD(s->CR, DMA_SxCR_MINC, 1);             /* walk through the buffer */
    MODIFY_FIELD(s->CR, DMA_SxCR_PSIZE, DMA_SIZE_WORD);/* 32-bit reads/writes of SAI DR */
    MODIFY_FIELD(s->CR, DMA_SxCR_MSIZE, DMA_SIZE_WORD);/* 32-bit words in memory */
    MODIFY_FIELD(s->CR, DMA_SxCR_CIRC, 1);             /* wrap to the start forever: this is the ping-pong */
    MODIFY_FIELD(s->CR, DMA_SxCR_PL, DMA_PRIO_VERY_HIGH); /* audio can't wait behind other DMA */
    /* FIFO left in direct mode (reset default): each request moves one word straight through. */
}

/* ============================================================================================
 *  PUBLIC: init and start
 * ============================================================================================ */

void audio_init(void)
{
    clocks_init();
    gpio_init();

    /* Block B owns the clock pins (PB12/PB9) and transmits to the DAC on PA9.
     * Block A has only a data pin (PC1); it borrows block B's BCLK/LRCLK internally. */
    sai_block_init(SAI1_Block_B, SAI_MODE_SLAVE_TX, SAI_SYNC_ASYNC);
    sai_block_init(SAI1_Block_A, SAI_MODE_SLAVE_RX, SAI_SYNC_INTERNAL);

    dma_stream_init(DMA2_Stream1, 0, DMA_DIR_PERIPH_TO_MEM, &SAI1_Block_A->DR, rx_buf, BUF_SAMPLES);
    dma_stream_init(DMA2_Stream4, 1, DMA_DIR_MEM_TO_PERIPH, &SAI1_Block_B->DR, tx_buf, BUF_SAMPLES);

    /* Only the RX stream interrupts: its half/complete events are the heartbeat that
     * drives processing. TX needs no interrupt; it's in lockstep with RX. */
    MODIFY_FIELD(DMA2_Stream1->CR, DMA_SxCR_HTIE, 1);  /* interrupt when half 0 is full */
    MODIFY_FIELD(DMA2_Stream1->CR, DMA_SxCR_TCIE, 1);  /* interrupt when half 1 is full (then wraps) */
    NVIC_SetPriority(DMA2_Stream1_IRQn, 0);            /* most urgent interrupt in the system */
    NVIC_EnableIRQ(DMA2_Stream1_IRQn);
}

void audio_start(void)
{
    /* Order matters:
     *  1. DMA streams on first, so they're ready the instant the SAI asks.
     *  2. SAI DMA requests on (DMAEN). TX immediately pre-fills its FIFO with silence.
     *  3. SAI blocks on. The synchronous block (A) first, then the async block (B) that owns
     *     the clocks. Both then wait for the next LRCLK falling edge and start on the same
     *     frame, which is what keeps RX and TX in lockstep. */

    /* Clear any stale flags. LIFCR/HIFCR are write-1-to-clear, so write them directly
     * (no MODIFY_FIELD: a read-modify-write could clear flags of other streams). */
    DMA2->LIFCR = DMA_LIFCR_CHTIF1 | DMA_LIFCR_CTCIF1 | DMA_LIFCR_CTEIF1 | DMA_LIFCR_CDMEIF1 | DMA_LIFCR_CFEIF1;
    DMA2->HIFCR = DMA_HIFCR_CHTIF4 | DMA_HIFCR_CTCIF4 | DMA_HIFCR_CTEIF4 | DMA_HIFCR_CDMEIF4 | DMA_HIFCR_CFEIF4;

    MODIFY_FIELD(DMA2_Stream1->CR, DMA_SxCR_EN, 1);    /* RX stream armed */
    MODIFY_FIELD(DMA2_Stream4->CR, DMA_SxCR_EN, 1);    /* TX stream armed */

    MODIFY_FIELD(SAI1_Block_A->CR1, SAI_xCR1_DMAEN, 1);
    MODIFY_FIELD(SAI1_Block_B->CR1, SAI_xCR1_DMAEN, 1);

    MODIFY_FIELD(SAI1_Block_A->CR1, SAI_xCR1_SAIEN, 1);   /* sync block: waits for block B */
    MODIFY_FIELD(SAI1_Block_B->CR1, SAI_xCR1_SAIEN, 1);   /* async block: both go on next frame */
}

/* ============================================================================================
 *  THE HEARTBEAT: RX DMA interrupt, every 2.67 ms
 * ============================================================================================ */

void DMA2_Stream1_IRQHandler(void)
{
    uint32_t isr = DMA2->LISR;

    /* Half transfer: the DMA has filled rx half 0 and moved on to half 1.
     * Half 0 is ours until the DMA wraps back round. */
    if (isr & DMA_LISR_HTIF1_Msk) {
        DMA2->LIFCR = DMA_LIFCR_CHTIF1;                         /* acknowledge, or it fires again */
        audio_process(&rx_buf[0], &tx_buf[0], HALF_FRAMES);
    }

    /* Transfer complete: rx half 1 is full and the DMA has wrapped back to half 0. */
    if (isr & DMA_LISR_TCIF1_Msk) {
        DMA2->LIFCR = DMA_LIFCR_CTCIF1;
        audio_process(&rx_buf[HALF_SAMPLES], &tx_buf[HALF_SAMPLES], HALF_FRAMES);
    }
}
