/* PCem-M4: CGA 文本模式 -> 串口 ANSI 终端渲染
 *
 * 开发板无屏幕，唯一的显示通道是 USART1。本模块把 CGA 文本模式显存
 * （80x25，字符+属性）增量渲染成 ANSI 终端内容：
 *   - 保存上一帧快照，逐行比较，只重绘变化行（115200 下 2000 字符/帧 约 20ms）
 *   - 默认忽略属性，只输出可见字符；可选把属性低 4 位高位映射为反显/加粗
 *   - 行尾去空白，减少串口流量
 *
 * 注意：BIOS POST 会直接往 0xB8000 写数据，渲染器只读快照，不参与模拟。
 */
#include "cga_console.h"
#include "uart.h"

#include <string.h>

static uint8_t s_prev[CGA_TEXT_BYTES];
static int s_prev_valid;
static int s_attr_mode = 1;
static int s_cursor_follow;

void cga_console_init(void)
{
    memset(s_prev, 0, sizeof(s_prev));
    s_prev_valid = 0;
    s_attr_mode = 1;
    s_cursor_follow = 0;
    uart_puts("\x1b[2J\x1b[H");
}

void cga_console_set_attr_mode(int mode)
{
    s_attr_mode = mode ? 1 : 0;
}

void cga_console_set_cursor_follow(int on)
{
    s_cursor_follow = on ? 1 : 0;
}

static void emit_cell(char ch, uint8_t attr, int last_attr)
{
    /* CGA 属性：bit0-3 前景色，bit4-6 背景色，bit7 闪烁 */
    if (s_attr_mode) {
        int fg = attr & 0x0F;
        int bg = (attr >> 4) & 0x07;
        int bold = (fg & 0x08) != 0;
        int fgbase = fg & 0x07;

        if (last_attr != attr) {
            uart_puts("\x1b[0");
            if (bold) {
                uart_puts(";1");
            }
            if (bg) {
                /* 背景色：30+ 前景 / 40+ 背景 */
                uart_printf(";%d", 40 + bg);
            }
            if (fgbase) {
                uart_printf(";%d", 30 + fgbase);
            }
            uart_putc('m');
        }
        /* 属性 0x70（背景白/反显）常见于 AMI BIOS 版权行 */
        if (bg == 7 || fgbase == 0) {
            /* 保持默认即可 */
        }
    }
    if (ch < 32) {
        uart_putc('.');
    } else {
        uart_putc(ch);
    }
}

/* 估算终端宽度用：去掉行尾空白，返回最后一个非空格下标+1 */
static int line_visible_len(const uint8_t *vram, int row)
{
    int col;
    for (col = CGA_TEXT_COLS - 1; col >= 0; col--) {
        uint8_t ch = vram[(row * CGA_TEXT_COLS + col) * 2];
        if (ch != 0x20 && ch != 0x00) {
            return col + 1;
        }
    }
    return 0;
}

int cga_console_update(const uint8_t *vram, uint8_t cursor_row, uint8_t cursor_col,
                       int force)
{
    int changed = 0;
    int bytes = 0;
    int row;

    if (!s_prev_valid) {
        force = 1;
    }

    for (row = 0; row < CGA_TEXT_ROWS; row++) {
        const uint8_t *cur = vram + row * CGA_TEXT_COLS * 2;
        const uint8_t *old = s_prev + row * CGA_TEXT_COLS * 2;
        int len;
        int col;
        int last_attr = -1;

        if (!force && memcmp(cur, old, CGA_TEXT_COLS * 2) == 0) {
            continue;
        }
        changed = 1;
        len = line_visible_len(vram, row);

        /* 光标定位到该行行首 */
        uart_printf("\x1b[%d;1H", row + 1);
        bytes += 8;
        for (col = 0; col < len; col++) {
            emit_cell((char)cur[col * 2], cur[col * 2 + 1], last_attr);
            if (last_attr != cur[col * 2 + 1]) {
                last_attr = cur[col * 2 + 1];
            }
            bytes++;
        }
        /* 清掉本行剩余部分（避免旧内容残留） */
        uart_puts("\x1b[K");
        uart_puts("\x1b[0m");
        memcpy((void *)old, cur, CGA_TEXT_COLS * 2);
    }

    if (s_cursor_follow) {
        uart_printf("\x1b[%d;%dH", cursor_row + 1, cursor_col + 1);
    }

    s_prev_valid = 1;
    return changed ? bytes : 0;
}
