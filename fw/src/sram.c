/* 23A512 serial SRAM driver (SPI mode 0, MSB first), bit-banged on EMPU GPIO. */
#include "sram.h"
#include "gpio.h"

#define CMD_READ    0x03u
#define CMD_WRITE   0x02u
#define CMD_WRMR    0x01u
#define CMD_RDMR    0x05u
#define CMD_RSTIO   0xFFu
#define MODE_SEQ    0x40u       /* sequential mode: address wraps across the whole chip */

#define CS_ALL      (GPIO_SRAM_CS(0) | GPIO_SRAM_CS(1) | GPIO_SRAM_CS(2) | GPIO_SRAM_CS(3))

static inline void cs_low(unsigned chip)  { gpio_write(GPIO_SRAM_CS(chip), 0); }
static inline void cs_high(void)          { gpio_write(CS_ALL, CS_ALL); }

static uint8_t xfer(uint8_t out)
{
    uint8_t in = 0;
    for (int i = 7; i >= 0; i--) {
        uint32_t si = ((out >> i) & 1u) ? GPIO_SRAM_SI : 0u;
        GPIO0_LB_MASKED(GPIO_SRAM_SCK | GPIO_SRAM_SI) = si;                 /* SCK low, data out */
        GPIO0_LB_MASKED(GPIO_SRAM_SCK | GPIO_SRAM_SI) = si | GPIO_SRAM_SCK; /* rising edge */
        in = (uint8_t)((in << 1) | ((gpio_read() & GPIO_SRAM_SO) ? 1u : 0u));
    }
    GPIO0_LB_MASKED(GPIO_SRAM_SCK) = 0;
    return in;
}

static void begin(unsigned chip, uint8_t cmd, uint16_t addr)
{
    cs_low(chip);
    xfer(cmd);
    xfer((uint8_t)(addr >> 8));
    xfer((uint8_t)addr);
}

void sram_init(void)
{
    /* drive levels first, then enable the outputs (FPGA keeps CS high until OUTEN) */
    gpio_write(CS_ALL | GPIO_SRAM_SCK | GPIO_SRAM_SI, CS_ALL);
    GPIO0_OUTENSET = CS_ALL | GPIO_SRAM_SCK | GPIO_SRAM_SI;

    for (unsigned c = 0; c < SRAM_CHIPS; c++) {
        cs_low(c);              /* leave SDI/SQI mode if a previous run used it */
        xfer(CMD_RSTIO);
        cs_high();
        cs_low(c);
        xfer(CMD_WRMR);
        xfer(MODE_SEQ);
        cs_high();
    }
}

void sram_read(uint32_t addr, void *buf, uint32_t len)
{
    uint8_t *p = buf;
    while (len) {
        unsigned chip = (addr >> 16) & 3u;
        uint32_t room = SRAM_CHIP_SIZE - (addr & 0xFFFFu);
        uint32_t n = len < room ? len : room;
        begin(chip, CMD_READ, (uint16_t)addr);
        for (uint32_t i = 0; i < n; i++)
            *p++ = xfer(0xFF);
        cs_high();
        addr += n;
        len -= n;
    }
}

void sram_write(uint32_t addr, const void *buf, uint32_t len)
{
    const uint8_t *p = buf;
    while (len) {
        unsigned chip = (addr >> 16) & 3u;
        uint32_t room = SRAM_CHIP_SIZE - (addr & 0xFFFFu);
        uint32_t n = len < room ? len : room;
        begin(chip, CMD_WRITE, (uint16_t)addr);
        for (uint32_t i = 0; i < n; i++)
            xfer(*p++);
        cs_high();
        addr += n;
        len -= n;
    }
}

void sram_fill(uint32_t addr, uint8_t val, uint32_t len)
{
    while (len) {
        unsigned chip = (addr >> 16) & 3u;
        uint32_t room = SRAM_CHIP_SIZE - (addr & 0xFFFFu);
        uint32_t n = len < room ? len : room;
        begin(chip, CMD_WRITE, (uint16_t)addr);
        for (uint32_t i = 0; i < n; i++)
            xfer(val);
        cs_high();
        addr += n;
        len -= n;
    }
}

/* Address-dependent pattern so that shorted/open address or CS lines show up. */
static uint8_t pattern(uint32_t a)
{
    return (uint8_t)(a ^ (a >> 8) ^ (a >> 16) ^ 0xA5u);
}

uint32_t sram_selftest(void)
{
    uint8_t buf[64];
    uint32_t ok = 0;

    /* write every chip completely first, then verify: catches CS cross-talk */
    for (uint32_t a = 0; a < SRAM_SIZE; a += sizeof buf) {
        for (unsigned i = 0; i < sizeof buf; i++)
            buf[i] = pattern(a + i);
        sram_write(a, buf, sizeof buf);
    }
    for (unsigned c = 0; c < SRAM_CHIPS; c++) {
        int good = 1;
        for (uint32_t a = c * SRAM_CHIP_SIZE; a < (c + 1) * SRAM_CHIP_SIZE && good; a += sizeof buf) {
            sram_read(a, buf, sizeof buf);
            for (unsigned i = 0; i < sizeof buf; i++)
                if (buf[i] != pattern(a + i)) { good = 0; break; }
        }
        if (good)
            ok |= 1u << c;
    }
    return ok;
}
