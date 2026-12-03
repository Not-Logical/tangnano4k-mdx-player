#include "opm.h"
#include "hw.h"

static uint8_t shadow[256];
static uint8_t shadow_valid[32];    /* 1 bit per register */

int opm_init(void)
{
    if (OPM_ID != OPM_ID_VALUE)
        return -1;
    opm_reset();
    return 0;
}

void opm_reset(void)
{
    uint32_t ctrl = OPM_CTRL;
    OPM_CTRL = ctrl | OPM_CTRL_IC;
    for (volatile int i = 0; i < 100; i++)
        ;
    OPM_CTRL = ctrl & ~OPM_CTRL_IC;
    while (OPM_STATUS & OPM_ST_RESET)   /* hardware stretches IC to >= 64 phiM cycles */
        ;
    for (int i = 0; i < 32; i++)
        shadow_valid[i] = 0;
}

void opm_write_force(uint8_t reg, uint8_t val)
{
    while (OPM_STATUS & OPM_ST_FULL)
        ;
    OPM_FIFO = ((uint32_t)reg << 8) | val;
    shadow[reg] = val;
    shadow_valid[reg >> 3] |= (uint8_t)(1u << (reg & 7));
}

void opm_write(uint8_t reg, uint8_t val)
{
    if (reg >= 0x20 && (shadow_valid[reg >> 3] & (1u << (reg & 7))) && shadow[reg] == val)
        return;
    opm_write_force(reg, val);
}

uint8_t opm_shadow(uint8_t reg)
{
    return shadow[reg];
}

void opm_flush(void)
{
    while (!(OPM_STATUS & OPM_ST_DONE))
        ;
}
