#ifndef REG_H
#define REG_H

#include "stm32f4xx.h"

/*
 * MODIFY_FIELD(reg, field, value)
 *
 * Write `value` into one named bit-field of a register and leave every other bit alone
 * (a read-modify-write). `field` is the CMSIS name without its suffix: CMSIS defines
 * field##_Pos (lowest bit number) and field##_Msk (the bits it covers) for every field.
 *
 *   MODIFY_FIELD(SAI1_Block_A->CR1, SAI_xCR1_DS, 6);
 *     -> CR1 = (CR1 & ~SAI_xCR1_DS_Msk) | ((6 << SAI_xCR1_DS_Pos) & SAI_xCR1_DS_Msk)
 *
 * Not for "write 1 to clear" registers such as DMA LIFCR/HIFCR: reading them back and
 * writing the result would clear flags you never meant to touch. Write those directly.
 */
#define MODIFY_FIELD(reg, field, value) \
    ((reg) = ((reg) & ~(field ## _Msk )) | \
            (((uint32_t)(value) << field ## _Pos) & field ## _Msk))

#endif /* REG_H */
