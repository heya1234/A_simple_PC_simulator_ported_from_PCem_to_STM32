#ifndef PCEM4_UART_H
#define PCEM4_UART_H

#include <stdint.h>

void uart_init(uint32_t baud);
void uart_putc(char c);
void uart_puts(const char *s);
int uart_getc_nonblock(void);
int uart_getc_blocking(void);
uint32_t uart_rx_overflow_count(void);

/* 简单格式化输出（不依赖 newlib printf，避免在 SRAM 里放大缓冲） */
void uart_printf(const char *fmt, ...);

#endif /* PCEM4_UART_H */
