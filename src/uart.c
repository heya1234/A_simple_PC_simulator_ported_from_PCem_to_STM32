/* PCem-M4: USART1 中断接收 + 轮询发送
 *
 * PA9/PA10 -> CH340 -> PC COM6, 115200 8N1。
 * RX 走 RXNE 中断写入环形缓冲，模拟器的键盘输入从这里取。
 */
#include "board.h"
#include "uart.h"

#include <stdarg.h>

#define RX_BUF_SIZE 4096u

static volatile uint8_t s_rx_buf[RX_BUF_SIZE];
static volatile uint16_t s_rx_head;
static volatile uint16_t s_rx_tail;
static volatile uint32_t s_rx_overflow;

void uart_init(uint32_t baud)
{
    uint32_t pclk2;
    uint32_t div;

    RCC->AHB1ENR |= CONSOLE_GPIOEN;
    RCC->APB2ENR |= CONSOLE_UARTEN;
    (void)RCC->APB2ENR;

    s_rx_head = 0;
    s_rx_tail = 0;
    s_rx_overflow = 0;

    CONSOLE_GPIO->MODER &= ~((3u << (CONSOLE_TX_PIN * 2)) |
                             (3u << (CONSOLE_RX_PIN * 2)));
    CONSOLE_GPIO->MODER |=  ((2u << (CONSOLE_TX_PIN * 2)) |
                             (2u << (CONSOLE_RX_PIN * 2)));
    CONSOLE_GPIO->OSPEEDR |= ((2u << (CONSOLE_TX_PIN * 2)) |
                              (2u << (CONSOLE_RX_PIN * 2)));
    CONSOLE_GPIO->PUPDR &= ~((3u << (CONSOLE_TX_PIN * 2)) |
                             (3u << (CONSOLE_RX_PIN * 2)));
    CONSOLE_GPIO->PUPDR |= (1u << (CONSOLE_RX_PIN * 2));   /* RX 上拉 */

    CONSOLE_GPIO->AFR[1] &= ~((0xFu << ((CONSOLE_TX_PIN - 8) * 4)) |
                              (0xFu << ((CONSOLE_RX_PIN - 8) * 4)));
    CONSOLE_GPIO->AFR[1] |=  ((7u << ((CONSOLE_TX_PIN - 8) * 4)) |
                              (7u << ((CONSOLE_RX_PIN - 8) * 4)));

    pclk2 = SystemCoreClock / 2;
    div = (pclk2 + baud / 2u) / baud;
    CONSOLE_UART->BRR = div;

    CONSOLE_UART->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_UE |
                        USART_CR1_RXNEIE;

    NVIC_SetPriority(USART1_IRQn, 2);
    NVIC_EnableIRQ(USART1_IRQn);
}

void USART1_IRQHandler(void)
{
    uint32_t sr = CONSOLE_UART->SR;

    if (sr & USART_SR_RXNE) {
        uint8_t c = (uint8_t)(CONSOLE_UART->DR & 0xFFu);
        uint16_t next = (uint16_t)((s_rx_head + 1u) % RX_BUF_SIZE);
        if (next != s_rx_tail) {
            s_rx_buf[s_rx_head] = c;
            s_rx_head = next;
        } else {
            s_rx_overflow++;
        }
    }
    if (sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE)) {
        (void)CONSOLE_UART->DR;
    }
}

void uart_putc(char c)
{
    while (!(CONSOLE_UART->SR & USART_SR_TXE)) {
    }
    CONSOLE_UART->DR = (uint32_t)(uint8_t)c;
}

void uart_puts(const char *s)
{
    while (*s) {
        if (*s == '\n') {
            uart_putc('\r');
        }
        uart_putc(*s++);
    }
}

int uart_getc_nonblock(void)
{
    if (s_rx_tail == s_rx_head) {
        return -1;
    }
    {
        uint8_t c = s_rx_buf[s_rx_tail];
        s_rx_tail = (uint16_t)((s_rx_tail + 1u) % RX_BUF_SIZE);
        return (int)c;
    }
}

int uart_getc_blocking(void)
{
    int c;
    while ((c = uart_getc_nonblock()) < 0) {
    }
    return c;
}

uint32_t uart_rx_overflow_count(void)
{
    return s_rx_overflow;
}

static void emit_num(uint32_t v, uint32_t base, int upper, int width, char padc)
{
    static const char lhex[] = "0123456789abcdef";
    static const char uhex[] = "0123456789ABCDEF";
    const char *digits = upper ? uhex : lhex;
    char buf[24];
    int n = 0;
    int pad;

    do {
        buf[n++] = digits[v % base];
        v /= base;
    } while (v && n < (int)sizeof(buf));

    for (pad = width - n; pad > 0; pad--) {
        uart_putc(padc);
    }
    while (n > 0) {
        uart_putc(buf[--n]);
    }
}

/* 极简 printf：支持 %s %c %u %d %x %X %p 与 0-填充宽度（%02x %08x） */
void uart_printf(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    while (*fmt) {
        int width = 0;
        char padc = ' ';
        int upper = 0;
        uint32_t base = 10;

        if (*fmt != '%') {
            uart_putc(*fmt++);
            continue;
        }
        fmt++;
        if (*fmt == '0') {
            padc = '0';
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }
        if (*fmt == 'X') {
            upper = 1;
            fmt++;
            base = 16;
        }
        switch (*fmt) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            uart_puts(s ? s : "(null)");
            break;
        }
        case 'c':
            uart_putc((char)va_arg(ap, int));
            break;
        case 'u':
            emit_num(va_arg(ap, uint32_t), base, upper, width, padc);
            break;
        case 'd': {
            int32_t v = va_arg(ap, int32_t);
            if (v < 0) {
                uart_putc('-');
                emit_num((uint32_t)(-(int64_t)v), 10u, 0, (width > 0) ? width - 1 : 0, padc);
            } else {
                emit_num((uint32_t)v, 10u, 0, width, padc);
            }
            break;
        }
        case 'x':
            emit_num(va_arg(ap, uint32_t), 16u, 0, width, padc);
            break;
        case 'p': {
            uintptr_t v = (uintptr_t)va_arg(ap, void *);
            uart_puts("0x");
            emit_num((uint32_t)v, 16u, 0, 8, '0');
            break;
        }
        case '%':
            uart_putc('%');
            break;
        default:
            if (*fmt) {
                uart_putc('%');
                uart_putc(*fmt);
            }
            break;
        }
        if (*fmt) {
            fmt++;
        }
    }
    va_end(ap);
}
