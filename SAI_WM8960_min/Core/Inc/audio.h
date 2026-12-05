#ifndef AUDIO_H
#define AUDIO_H

/* Real-time audio path: SAI1 (as I2S slave) + DMA2 + ping-pong buffers.
 * See the big comment at the top of audio.c for how it all fits together. */

/* Clocks, pins, SAI blocks and DMA streams. Nothing moves yet. */
void audio_init(void);

/* Enable DMA and SAI. Audio flows from the next LRCLK edge the codec sends. */
void audio_start(void);

#endif /* AUDIO_H */
