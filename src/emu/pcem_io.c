/* PCem-M4: IO 端口分发（PCem V17 io.c 的区间表精简版）
 *
 * PCem 原版使用 65536 项的 6 张指针表（约 1.5MB BSS），在 STM32 上改为
 * 有序区间表：设备注册 base..base+size-1，查找时从后往前匹配（后注册优先，
 * 与 PCem 的语义一致：后注册的 handler 覆盖先注册的）。
 *
 * 未注册的端口：读返回 0xFF，写丢弃——与真实 ISA 总线浮空行为一致。
 */
#include <string.h>

#include "ibm.h"
#include "io.h"

#define IO_MAX_HANDLERS 64

typedef struct {
    uint16_t base;
    uint16_t end;
    uint8_t (*inb)(uint16_t addr, void *priv);
    uint16_t (*inw)(uint16_t addr, void *priv);
    uint32_t (*inl)(uint16_t addr, void *priv);
    void (*outb)(uint16_t addr, uint8_t val, void *priv);
    void (*outw)(uint16_t addr, uint16_t val, void *priv);
    void (*outl)(uint16_t addr, uint32_t val, void *priv);
    void * priv;
} io_handler_t;

static io_handler_t io_handlers[IO_MAX_HANDLERS];
static int io_handler_count;

/* 统计：未处理端口访问（调试用） */
volatile uint32_t pcem4_io_unhandled_read;
volatile uint32_t pcem4_io_unhandled_write;

void io_init(void)
{
    io_handler_count = 0;
    memset(io_handlers, 0, sizeof(io_handlers));
    pcem4_io_unhandled_read = 0;
    pcem4_io_unhandled_write = 0;
}

void io_sethandler(uint16_t base, int size,
                   uint8_t (*inb)(uint16_t addr, void *priv),
                   uint16_t (*inw)(uint16_t addr, void *priv),
                   uint32_t (*inl)(uint16_t addr, void *priv),
                   void (*outb)(uint16_t addr, uint8_t val, void *priv),
                   void (*outw)(uint16_t addr, uint16_t val, void *priv),
                   void (*outl)(uint16_t addr, uint32_t val, void *priv),
                   void *priv)
{
    int i;

    if (size <= 0 || io_handler_count >= IO_MAX_HANDLERS) {
        return;
    }
    /* 已存在完全相同的 handler：覆盖 */
    for (i = 0; i < io_handler_count; i++) {
        io_handler_t *h = &io_handlers[i];
        if (h->base == base && h->end == (uint16_t)(base + size - 1) && h->priv == priv) {
            h->inb = inb;
            h->inw = inw;
            h->inl = inl;
            h->outb = outb;
            h->outw = outw;
            h->outl = outl;
            return;
        }
    }
    {
        io_handler_t *h = &io_handlers[io_handler_count++];
        h->base = base;
        h->end = (uint16_t)(base + size - 1);
        h->inb = inb;
        h->inw = inw;
        h->inl = inl;
        h->outb = outb;
        h->outw = outw;
        h->outl = outl;
        h->priv = priv;
    }
}

void io_removehandler(uint16_t base, int size,
                      uint8_t (*inb)(uint16_t addr, void *priv),
                      uint16_t (*inw)(uint16_t addr, void *priv),
                      uint32_t (*inl)(uint16_t addr, void *priv),
                      void (*outb)(uint16_t addr, uint8_t val, void *priv),
                      void (*outw)(uint16_t addr, uint16_t val, void *priv),
                      void (*outl)(uint16_t addr, uint32_t val, void *priv),
                      void *priv)
{
    int i;
    for (i = 0; i < io_handler_count; i++) {
        io_handler_t *h = &io_handlers[i];
        if (h->base == base && h->end == (uint16_t)(base + size - 1) && h->priv == priv) {
            h->inb = inb;
            h->inw = inw;
            h->inl = inl;
            h->outb = outb;
            h->outw = outw;
            h->outl = outl;
            return;
        }
    }
}

static io_handler_t *io_find(uint16_t port)
{
    int i;
    for (i = io_handler_count - 1; i >= 0; i--) {
        io_handler_t *h = &io_handlers[i];
        if (port >= h->base && port <= h->end) {
            return h;
        }
    }
    return NULL;
}

uint8_t inb(uint16_t port)
{
    io_handler_t *h = io_find(port);
    if (h && h->inb) {
        return h->inb(port, h->priv);
    }
    pcem4_io_unhandled_read++;
    return 0xFF;
}

uint16_t inw(uint16_t port)
{
    io_handler_t *h = io_find(port);
    if (h && h->inw) {
        return h->inw(port, h->priv);
    }
    if (h && h->inb) {
        return h->inb(port, h->priv) | (h->inb(port + 1, h->priv) << 8);
    }
    pcem4_io_unhandled_read++;
    return 0xFFFF;
}

uint32_t inl(uint16_t port)
{
    io_handler_t *h = io_find(port);
    if (h && h->inl) {
        return h->inl(port, h->priv);
    }
    if (h && h->inw) {
        return h->inw(port, h->priv) | (h->inw(port + 2, h->priv) << 16);
    }
    pcem4_io_unhandled_read++;
    return 0xFFFFFFFF;
}

void outb(uint16_t port, uint8_t val)
{
    io_handler_t *h = io_find(port);
    if (h && h->outb) {
        h->outb(port, val, h->priv);
        return;
    }
    pcem4_io_unhandled_write++;
}

void outw(uint16_t port, uint16_t val)
{
    io_handler_t *h = io_find(port);
    if (h && h->outw) {
        h->outw(port, val, h->priv);
        return;
    }
    if (h && h->outb) {
        h->outb(port, val, h->priv);
        h->outb(port + 1, val >> 8, h->priv);
        return;
    }
    pcem4_io_unhandled_write++;
}

void outl(uint16_t port, uint32_t val)
{
    io_handler_t *h = io_find(port);
    if (h && h->outl) {
        h->outl(port, val, h->priv);
        return;
    }
    if (h && h->outw) {
        h->outw(port, val, h->priv);
        h->outw(port + 2, val >> 16, h->priv);
        return;
    }
    pcem4_io_unhandled_write++;
}
