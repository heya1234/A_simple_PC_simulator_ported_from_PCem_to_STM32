/* PCem-M4: 串口键盘 → AT 扫描码（PS/2 set 1）
 *
 * 开发板没有键盘，用串口终端（PuTTY 等）输入：
 *   - 可打印字符按 US 键盘布局映射
 *   - Enter/Backspace/Tab/Esc 直接映射
 *   - Esc 开头的序列：
 *       CSI ... ~   ：方向键、F1-F12、Del/Home/End/PgUp/PgDn/Insert（xterm 键位）
 *       SS3 单字符  ：ESC O P/Q/R/S = F1-F4，ESC O A-D = 方向键（VT100）
 *       CSI ... P-S ：带修饰键的 F1-F4（如 ESC[1;2P）
 *       ESC [ [ A-E ：Linux console 的 F1-F5
 * 扫描码通过 keyboard_send_scancode(code, is_break) 送 PCem 键盘队列。
 *
 * 调试：串口输入 '#' 切换键盘回显（默认关闭）：收到的字节与送出的扫描码会打印。
 */
#include <string.h>

#include "ibm.h"
#include "keyboard.h"

#include "uart.h"
#include "board.h"
#include "pcem_port.h"

int keyboard_debug = 0;

static int esc_state;
static int esc_buf[8];
static int esc_len;
static uint32_t last_rx_cyc;

/* PC set 1 扫描码（make code） */
#define SC_ESC     0x01
#define SC_1       0x02
#define SC_2       0x03
#define SC_3       0x04
#define SC_4       0x05
#define SC_5       0x06
#define SC_6       0x07
#define SC_7       0x08
#define SC_8       0x09
#define SC_9       0x0A
#define SC_0       0x0B
#define SC_MINUS   0x0C
#define SC_EQUAL   0x0D
#define SC_BACKSP  0x0E
#define SC_TAB     0x0F
#define SC_Q       0x10
#define SC_W       0x11
#define SC_E       0x12
#define SC_R       0x13
#define SC_T       0x14
#define SC_Y       0x15
#define SC_U       0x16
#define SC_I       0x17
#define SC_O       0x18
#define SC_P       0x19
#define SC_LBRACK  0x1A
#define SC_RBRACK  0x1B
#define SC_ENTER   0x1C
#define SC_CTRL    0x1D
#define SC_A       0x1E
#define SC_S       0x1F
#define SC_D       0x20
#define SC_F       0x21
#define SC_G       0x22
#define SC_H       0x23
#define SC_J       0x24
#define SC_K       0x25
#define SC_L       0x26
#define SC_SEMI    0x27
#define SC_QUOTE   0x28
#define SC_GRAVE   0x29
#define SC_LSHIFT  0x2A
#define SC_BACKSL  0x2B
#define SC_Z       0x2C
#define SC_X       0x2D
#define SC_C       0x2E
#define SC_V       0x2F
#define SC_B       0x30
#define SC_N       0x31
#define SC_M       0x32
#define SC_COMMA   0x33
#define SC_PERIOD  0x34
#define SC_SLASH   0x35
#define SC_RSHIFT  0x36
#define SC_ASTERISK 0x37
#define SC_ALT     0x38
#define SC_SPACE   0x39
#define SC_CAPSLK  0x3A
#define SC_F1      0x3B
#define SC_F2      0x3C
#define SC_F3      0x3D
#define SC_F4      0x3E
#define SC_F5      0x3F
#define SC_F6      0x40
#define SC_F7      0x41
#define SC_F8      0x42
#define SC_F9      0x43
#define SC_F10     0x44
#define SC_HOME    0x47
#define SC_UP      0x48
#define SC_PGUP    0x49
#define SC_LEFT    0x4B
#define SC_RIGHT   0x4D
#define SC_END     0x4F
#define SC_DOWN    0x50
#define SC_PGDN    0x51
#define SC_INSERT  0x52
#define SC_DELETE  0x53
#define SC_F11     0x57
#define SC_F12     0x58

#define KBD_TIMEOUT_ESC   100u
#define KBD_TIMEOUT_SEQ   200u

static int ascii_to_scancode(int c, int *shift)
{
    static const signed char map_lower[128] = {
        [0x20] = SC_SPACE, [0x27] = SC_QUOTE, [0x28] = SC_9, [0x29] = SC_0,
        [0x2A] = SC_8, [0x2B] = SC_EQUAL, [0x2C] = SC_COMMA, [0x2D] = SC_MINUS,
        [0x2E] = SC_PERIOD, [0x2F] = SC_SLASH,
        [0x30] = SC_0, [0x31] = SC_1, [0x32] = SC_2, [0x33] = SC_3, [0x34] = SC_4,
        [0x35] = SC_5, [0x36] = SC_6, [0x37] = SC_7, [0x38] = SC_8, [0x39] = SC_9,
        [0x3B] = SC_SEMI, [0x3D] = SC_EQUAL,
        [0x61] = SC_A, [0x62] = SC_B, [0x63] = SC_C, [0x64] = SC_D, [0x65] = SC_E,
        [0x66] = SC_F, [0x67] = SC_G, [0x68] = SC_H, [0x69] = SC_I, [0x6A] = SC_J,
        [0x6B] = SC_K, [0x6C] = SC_L, [0x6D] = SC_M, [0x6E] = SC_N, [0x6F] = SC_O,
        [0x70] = SC_P, [0x71] = SC_Q, [0x72] = SC_R, [0x73] = SC_S, [0x74] = SC_T,
        [0x75] = SC_U, [0x76] = SC_V, [0x77] = SC_W, [0x78] = SC_X, [0x79] = SC_Y,
        [0x7A] = SC_Z, [0x5B] = SC_LBRACK, [0x5C] = SC_BACKSL, [0x5D] = SC_RBRACK,
        [0x60] = SC_GRAVE
    };
    static const signed char map_upper[128] = {
        [0x20] = SC_SPACE, [0x22] = SC_QUOTE, [0x28] = SC_9, [0x29] = SC_0,
        [0x2A] = SC_8, [0x2B] = SC_EQUAL, [0x3C] = SC_COMMA, [0x3E] = SC_PERIOD,
        [0x3F] = SC_SLASH, [0x3A] = SC_SEMI, [0x21] = SC_1, [0x40] = SC_2,
        [0x23] = SC_3, [0x24] = SC_4, [0x25] = SC_5, [0x5E] = SC_6, [0x26] = SC_7,
        [0x5F] = SC_MINUS, [0x7B] = SC_LBRACK, [0x7C] = SC_BACKSL,
        [0x7D] = SC_RBRACK, [0x7E] = SC_GRAVE
    };
    int shift_local = 0;
    int code = -1;

    if (c >= 'A' && c <= 'Z') {
        code = map_lower[c - 'A' + 'a'];
        shift_local = 1;
    } else if (c >= 'a' && c <= 'z') {
        code = map_lower[c];
    } else if (c >= 32 && c < 127) {
        code = map_upper[c];
        if (code < 0) {
            code = map_lower[c];
        } else {
            shift_local = 1;
        }
    }
    *shift = shift_local;
    return code;
}

static void key_tap(int scancode, int shift)
{
    if (keyboard_debug) {
        uart_printf("[k] tap %02x sh=%d\n", scancode, shift);
    }
    if (shift) {
        keyboard_send_scancode(SC_LSHIFT, 0);
    }
    keyboard_send_scancode(scancode, 0);
    keyboard_send_scancode(scancode, 1);
    if (shift) {
        keyboard_send_scancode(SC_LSHIFT, 1);
    }
}

/* 处理 ESC [ ... 字母/~ 的 CSI 序列 */
static void csi_dispatch(const int *buf, int len, char final)
{
    int ident = 0;
    int second = 0;
    int seen_sep = 0;
    int i;

    for (i = 0; i < len; i++) {
        if (buf[i] >= '0' && buf[i] <= '9') {
            if (seen_sep) {
                second = second * 10 + (buf[i] - '0');
            } else {
                ident = ident * 10 + (buf[i] - '0');
            }
        } else if (buf[i] == ';') {
            seen_sep = 1;
        }
    }
    (void)second;

    switch (final) {
    case 'A': key_tap(SC_UP, 0); return;
    case 'B': key_tap(SC_DOWN, 0); return;
    case 'C': key_tap(SC_RIGHT, 0); return;
    case 'D': key_tap(SC_LEFT, 0); return;
    case 'H': key_tap(SC_HOME, 0); return;
    case 'F': key_tap(SC_END, 0); return;
    case 'P': key_tap(SC_F1, 0); return;
    case 'Q': key_tap(SC_F2, 0); return;
    case 'R': key_tap(SC_F3, 0); return;
    case 'S': key_tap(SC_F4, 0); return;
    case '~':
        switch (ident) {
        case 1: key_tap(SC_HOME, 0); break;
        case 2: key_tap(SC_INSERT, 0); break;
        case 3: key_tap(SC_DELETE, 0); break;
        case 4: key_tap(SC_END, 0); break;
        case 5: key_tap(SC_PGUP, 0); break;
        case 6: key_tap(SC_PGDN, 0); break;
        case 11: key_tap(SC_F1, 0); break;
        case 12: key_tap(SC_F2, 0); break;
        case 13: key_tap(SC_F3, 0); break;
        case 14: key_tap(SC_F4, 0); break;
        case 15: key_tap(SC_F5, 0); break;
        case 17: key_tap(SC_F6, 0); break;
        case 18: key_tap(SC_F7, 0); break;
        case 19: key_tap(SC_F8, 0); break;
        case 20: key_tap(SC_F9, 0); break;
        case 21: key_tap(SC_F10, 0); break;
        case 23: key_tap(SC_F11, 0); break;
        case 24: key_tap(SC_F12, 0); break;
        default: break;
        }
        return;
    default:
        return;
    }
}

static void handle_key(int c)
{
    switch (c) {
    case 0x1B:
        esc_state = 1;
        esc_len = 0;
        break;
    case '\r':
    case '\n':
        key_tap(SC_ENTER, 0);
        break;
    case 0x7F:
    case 0x08:
        key_tap(SC_BACKSP, 0);
        break;
    case '\t':
        key_tap(SC_TAB, 0);
        break;
    default: {
        int shift = 0;
        int code = ascii_to_scancode(c, &shift);
        if (code >= 0) {
            key_tap(code, shift);
        }
        break;
    }
    }
}

void pcem4_keyboard_tick(void)
{
    int c;

    while ((c = uart_getc_nonblock()) >= 0) {
        last_rx_cyc = DWT->CYCCNT;

        if (c == '#') {
            keyboard_debug = keyboard_debug ? 0 : 1;
            uart_puts(keyboard_debug ? "[k] debug on\n" : "[k] debug off\n");
            esc_state = 0;
            esc_len = 0;
            continue;
        }
        if (keyboard_debug) {
            uart_printf("[k] rx %02x\n", c);
        }

        if (esc_state == 1) {
            if (c == '[') {
                esc_state = 2;
                esc_len = 0;
                continue;
            }
            if (c == 'O') {
                esc_state = 3;
                esc_len = 0;
                continue;
            }
            esc_state = 0;
            key_tap(SC_ESC, 0);
        }

        if (esc_state == 2) {
            if (c == '[' && esc_len == 0) {
                esc_state = 4;          /* Linux console: ESC [ [ A-E */
                continue;
            }
            if (c >= 0x40 && c <= 0x7E && !(c >= '0' && c <= '9') && c != ';') {
                csi_dispatch(esc_buf, esc_len, (char)c);
                esc_state = 0;
                esc_len = 0;
                continue;
            }
            if (esc_len < (int)(sizeof(esc_buf) / sizeof(esc_buf[0]))) {
                esc_buf[esc_len++] = c;
            }
            continue;
        }
        if (esc_state == 3) {
            switch (c) {
            case 'P': key_tap(SC_F1, 0); break;
            case 'Q': key_tap(SC_F2, 0); break;
            case 'R': key_tap(SC_F3, 0); break;
            case 'S': key_tap(SC_F4, 0); break;
            case 'A': key_tap(SC_UP, 0); break;
            case 'B': key_tap(SC_DOWN, 0); break;
            case 'C': key_tap(SC_RIGHT, 0); break;
            case 'D': key_tap(SC_LEFT, 0); break;
            case 'H': key_tap(SC_HOME, 0); break;
            case 'F': key_tap(SC_END, 0); break;
            default: break;
            }
            esc_state = 0;
            continue;
        }
        if (esc_state == 4) {
            switch (c) {
            case 'A': key_tap(SC_F1, 0); break;
            case 'B': key_tap(SC_F2, 0); break;
            case 'C': key_tap(SC_F3, 0); break;
            case 'D': key_tap(SC_F4, 0); break;
            case 'E': key_tap(SC_F5, 0); break;
            default: break;
            }
            esc_state = 0;
            continue;
        }

        handle_key(c);
    }

    /* Esc 序列超时处理：单独的 Esc 在 100ms 后送出；不完整序列丢弃 */
    if (esc_state != 0) {
        uint32_t dt = DWT->CYCCNT - last_rx_cyc;
        if (esc_state == 1 && dt > KBD_TIMEOUT_ESC * 180000u) {
            key_tap(SC_ESC, 0);
            esc_state = 0;
            esc_len = 0;
        } else if (esc_state >= 2 && dt > KBD_TIMEOUT_SEQ * 180000u) {
            esc_state = 0;
            esc_len = 0;
        }
    }
}
