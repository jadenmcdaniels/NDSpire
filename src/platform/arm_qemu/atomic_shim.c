/* ARMv5 has no LDREX/STREX, so GCC turns std::atomic<T>::exchange into calls
 * to __atomic_exchange_N, which libatomic would provide (the Ndless
 * toolchain has none). The headless build runs on one thread with no
 * interrupt handlers touching these, so a plain load and store is exact. */
#include <stdint.h>

uint8_t __atomic_exchange_1(volatile void *p, uint8_t v, int order)
{
    (void) order;
    uint8_t old = *(volatile uint8_t *) p;
    *(volatile uint8_t *) p = v;
    return old;
}

uint16_t __atomic_exchange_2(volatile void *p, uint16_t v, int order)
{
    (void) order;
    uint16_t old = *(volatile uint16_t *) p;
    *(volatile uint16_t *) p = v;
    return old;
}

uint32_t __atomic_exchange_4(volatile void *p, uint32_t v, int order)
{
    (void) order;
    uint32_t old = *(volatile uint32_t *) p;
    *(volatile uint32_t *) p = v;
    return old;
}
