/* PDX loader, see pdx.h. */
#include "pdx.h"
#include "hram.h"
#include "pcm.h"
#include "ff.h"

static char     loaded_name[40];
static uint32_t loaded_size;

static int same_name(const char *a, const char *b)
{
    while (*a && *b) {
        char x = *a++, y = *b++;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y)
            return 0;
    }
    return *a == *b;
}

int pdx_load(const char *name, const char *song_path)
{
    static FIL f;               /* FF_FS_TINY: a FIL is small, the sector buffer is shared */
    char path[40];
    int i = 0, has_dot = 0;

    /* folder of the song ("DIR/" or nothing) */
    int slash = -1;
    for (int k = 0; song_path[k]; k++)
        if (song_path[k] == '/') slash = k;
    for (int k = 0; k <= slash && i < 16; k++)
        path[i++] = song_path[k];

    for (int k = 0; name[k] && k < 15; k++) {
        if (name[k] == '.')
            has_dot = 1;
        path[i++] = name[k];
    }
    if (!has_dot) {
        path[i++] = '.';
        path[i++] = 'P';
        path[i++] = 'D';
        path[i++] = 'X';
    }
    path[i] = 0;

    if (loaded_size && same_name(path, loaded_name))
        return PDX_OK;

    pcm_all_off();
    pcm_enable(0);
    loaded_size = 0;
    loaded_name[0] = 0;

    if (f_open(&f, path, FA_READ) != FR_OK) {
        pcm_enable(1);
        return PDX_ERR_OPEN;
    }
    uint32_t size = (uint32_t)f_size(&f);
    if (size < PDX_SAMPLES * 8u || size > DIR_HRAM_BASE) {   /* folder list, font and MDX live above */
        f_close(&f);
        pcm_enable(1);
        return PDX_ERR_SIZE;
    }

    uint32_t buf[32];           /* 128 bytes on the stack, word aligned */
    uint32_t a = 0;
    int err = PDX_OK;
    while (a < size) {
        UINT br = 0;
        if (f_read(&f, buf, sizeof buf, &br) != FR_OK || br == 0) {
            err = PDX_ERR_IO;
            break;
        }
        hram_write(a, buf, br);
        a += br;
    }
    f_close(&f);

    if (err == PDX_OK) {
        loaded_size = size;
        for (i = 0; path[i] && i < 39; i++)
            loaded_name[i] = path[i];
        loaded_name[i] = 0;
    }
    pcm_enable(1);
    return err;
}

int pdx_loaded(void)
{
    return loaded_size != 0;
}

uint32_t pdx_size(void)
{
    return loaded_size;
}

int pdx_sample(int n, uint32_t *addr, uint32_t *len)
{
    uint8_t e[8];
    if (!loaded_size || n < 0 || n >= PDX_SAMPLES)
        return 0;
    pcm_mem_read((uint32_t)n * 8u, e, 8);
    uint32_t ofs = ((uint32_t)e[0] << 24) | ((uint32_t)e[1] << 16) | ((uint32_t)e[2] << 8) | e[3];
    uint32_t l   = ((uint32_t)e[4] << 24) | ((uint32_t)e[5] << 16) | ((uint32_t)e[6] << 8) | e[7];
    if (l == 0 || ofs >= loaded_size)
        return 0;
    if (l > loaded_size - ofs)
        l = loaded_size - ofs;
    *addr = ofs;
    *len = l;
    return 1;
}
