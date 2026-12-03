#include <stdint.h>
#include <stddef.h>

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _stack_top;
extern int main(void);
void systick_handler(void);

void reset_handler(void)
{
    uint32_t *src = &_sidata;
    for (uint32_t *dst = &_sdata; dst < &_edata;)
        *dst++ = *src++;
    for (uint32_t *dst = &_sbss; dst < &_ebss;)
        *dst++ = 0;
    main();
    for (;;)
        ;
}

static void default_handler(void)
{
    for (;;)
        ;
}

__attribute__((section(".isr_vector"), used))
static void (*const vectors[])(void) = {
    (void (*)(void))&_stack_top,
    reset_handler,
    default_handler,    /* NMI */
    default_handler,    /* HardFault */
    default_handler,    /* MemManage */
    default_handler,    /* BusFault */
    default_handler,    /* UsageFault */
    0, 0, 0, 0,
    default_handler,    /* SVCall */
    default_handler,    /* DebugMon */
    0,
    default_handler,    /* PendSV */
    systick_handler,    /* SysTick */
};

/* gcc may emit calls to these even with -ffreestanding */
void *memset(void *s, int c, size_t n)
{
    uint8_t *p = s;
    while (n--)
        *p++ = (uint8_t)c;
    return s;
}

void *memcpy(void *d, const void *s, size_t n)
{
    uint8_t *dp = d;
    const uint8_t *sp = s;
    while (n--)
        *dp++ = *sp++;
    return d;
}
