/* PCem-M4: newlib 堆（SDRAM 中 6MB，供 PCem 的 malloc/free 使用） */
#include <stddef.h>
#include <stdint.h>

#include "pcem_port.h"
#include "uart.h"

static uint8_t *s_heap_cur = (uint8_t *)PCEM4_HEAP_ADDR;

static void *heap_alloc(ptrdiff_t incr)
{
    uint8_t *prev = s_heap_cur;
    if ((intptr_t)incr < 0 || s_heap_cur + incr > (uint8_t *)PCEM4_HEAP_END) {
        return (void *)-1;
    }
    s_heap_cur += incr;
    return prev;
}

void *sbrk(ptrdiff_t incr)
{
    return heap_alloc(incr);
}

/* newlib 使用 _sbrk 符号 */
void *_sbrk(ptrdiff_t incr)
{
    return heap_alloc(incr);
}
