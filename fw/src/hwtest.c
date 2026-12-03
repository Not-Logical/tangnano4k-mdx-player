/* Hardware bring-up test for the Tang Nano 4K MDX player.
 *   - UART log (115200 8N1 on pin 47)
 *   - SSD1315 OLED text output
 *   - 4 x 23A512 serial SRAM self test
 *   - microSD init/capacity, FatFs mount and root directory listing
 *   - IKAOPM test tone through PCM5102 (48 kHz I2S)
 *   - switch states shown live on the OLED (SW1..SW4, on-board S1/S2)
 */
#include <stdint.h>
#include "hw.h"
#include "timer.h"
#include "uart.h"
#include "oled.h"
#include "sram.h"
#include "sd.h"
#include "opm.h"
#include "ff.h"

static void log_line(const char *s)
{
    uart_puts(s);
    uart_puts("\n");
}

static void u32_to_dec(uint32_t v, char *out)
{
    char tmp[11];
    int n = 0;
    do { tmp[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) *out++ = tmp[--n];
    *out = 0;
}

static char *append(char *dst, const char *src)
{
    while (*src) *dst++ = *src++;
    *dst = 0;
    return dst;
}

/* A4-ish test tone on channel 0: one carrier operator, sine, sustained. */
static void opm_tone(int on)
{
    if (on) {
        opm_write(0x20, 0xC7);          /* RL=both, FB=0, CON=7 */
        opm_write(0x38, 0x00);          /* PMS/AMS */
        for (int op = 0; op < 4; op++) {
            uint8_t s = (uint8_t)(op * 8);
            opm_write(0x40 + s, 0x01);              /* DT1=0, MUL=1 */
            opm_write(0x60 + s, op == 0 ? 0x10 : 0x7F); /* only M1 audible */
            opm_write(0x80 + s, 0x1F);              /* KS=0, AR=31 */
            opm_write(0xA0 + s, 0x00);              /* D1R */
            opm_write(0xC0 + s, 0x00);              /* D2R */
            opm_write(0xE0 + s, 0x0F);              /* D1L=0, RR=15 */
        }
        opm_write(0x28, 0x4A);          /* KC: octave 4, note A */
        opm_write(0x30, 0x00);          /* KF */
        opm_write_force(0x08, 0x78);    /* key on, all slots, ch0 */
    } else {
        opm_write_force(0x08, 0x00);    /* key off ch0 */
    }
}

int main(void)
{
    char line[32];
    char *p;

    timer_init();
    uart_init(115200);
    log_line("");
    log_line("Tang Nano 4K MDX player - hardware test");

    /* OLED */
    int oled_ok = (oled_init() == 0);
    log_line(oled_ok ? "OLED: ok" : "OLED: no ACK at 0x3C");
    oled_puts(0, 0, "MDX player HW test");

    /* serial SRAM */
    sram_init();
    oled_puts(0, 1, "SRAM: testing...");
    uint32_t t0 = millis();
    uint32_t sram_ok = sram_selftest();
    uint32_t dt = millis() - t0;
    p = append(line, "SRAM:");
    for (unsigned c = 0; c < SRAM_CHIPS; c++) {
        *p++ = ' ';
        *p++ = (char)('0' + c);
        *p++ = (sram_ok & (1u << c)) ? '+' : '-';
    }
    *p = 0;
    oled_clear_row(1);
    oled_puts(0, 1, line);
    uart_puts(line);
    uart_puts("  (");
    uart_putdec((int32_t)dt);
    uart_puts(" ms for 256 KB write+verify)\n");

    /* microSD */
    int type = sd_init();
    static const char *const type_name[] = { "none", "SDv1", "SDSC", "SDHC" };
    p = append(line, "SD: ");
    p = append(p, type_name[type]);
    if (type != SD_NONE) {
        uint32_t mb = sd_sectors() / 2048u;
        char num[11];
        u32_to_dec(mb, num);
        p = append(p, " ");
        p = append(p, num);
        p = append(p, "MB");
    }
    oled_puts(0, 2, line);
    log_line(line);

    /* FAT file system: mount and list the root directory */
    if (type != SD_NONE) {
        static FATFS fs;
        static DIR dir;
        static FILINFO fno;
        FRESULT fr = f_mount(&fs, "", 1);
        if (fr != FR_OK) {
            p = append(line, "FAT: mount err ");
            u32_to_dec((uint32_t)fr, p);
            oled_puts(0, 4, line);
            log_line(line);
        } else if (f_opendir(&dir, "/") == FR_OK) {
            uint32_t files = 0, mdx = 0;
            const char *first = 0;
            static char first_name[OLED_COLS + 1];
            log_line("root directory:");
            while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0]) {
                const char *n = fno.altname[0] ? fno.altname : fno.fname;  /* 8.3 name always opens */
                uart_puts((fno.fattrib & AM_DIR) ? "  <DIR> " : "  ");
                uart_puts(fno.fname);
                uart_puts("  [");
                uart_puts(n);
                uart_puts("]  ");
                uart_putdec((int32_t)fno.fsize);
                uart_puts("\n");
                files++;
                /* count *.MDX by the 8.3 extension */
                const char *e = n;
                while (*e && *e != '.') e++;
                if (e[0] == '.' && (e[1] | 0x20) == 'm' && (e[2] | 0x20) == 'd' && (e[3] | 0x20) == 'x') {
                    if (!mdx) {
                        int i = 0;
                        while (n[i] && i < OLED_COLS) { first_name[i] = n[i]; i++; }
                        first_name[i] = 0;
                        first = first_name;
                    }
                    mdx++;
                }
            }
            f_closedir(&dir);
            p = append(line, "FAT: ");
            u32_to_dec(files, p); while (*p) p++;
            p = append(p, " ent ");
            u32_to_dec(mdx, p); while (*p) p++;
            append(p, " MDX");
            oled_puts(0, 4, line);
            log_line(line);
            if (first)
                oled_puts(0, 7, first);
        }
    }

    /* OPM / DAC */
    if (opm_init() == 0) {
        OPM_CTRL = OPM_CTRL_ATT(1);
        opm_tone(1);
        oled_puts(0, 3, "OPM: tone 1s");
        log_line("OPM: ok, test tone for 1 s");
        delay_ms(1000);
        opm_tone(0);
        oled_puts(0, 3, "OPM: ok      ");
    } else {
        oled_puts(0, 3, "OPM: no bridge");
        log_line("OPM: bridge ID mismatch");
    }

    oled_puts(0, 5, "keys: S1 S2 1 2 3 4");
    log_line("press keys; S1 replays the tone");

    uint32_t prev = 0xFFFFFFFFu;
    for (;;) {
        uint32_t k = (OPM_STATUS & OPM_ST_KEYS_MASK) >> 8;   /* {SW4..SW1, S2, S1} */
        if (k != prev) {
            /* columns match the "keys:" header: S1 S2 1 2 3 4 */
            static const uint8_t col[6] = { 6, 9, 12, 14, 16, 18 };
            oled_clear_row(6);
            for (int i = 0; i < 6; i++)
                oled_puts(col[i], 6, (k & (1u << i)) ? "*" : ".");
            opm_tone((k & 1u) != 0);
            uart_puts("keys=");
            uart_puthex(k, 2);
            uart_puts("\n");
            prev = k;
        }
        delay_ms(10);
    }
}
