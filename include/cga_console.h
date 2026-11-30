#ifndef PCEM4_CGA_CONSOLE_H
#define PCEM4_CGA_CONSOLE_H

#include <stdint.h>

/* CGA 文本模式 80x25 显存：4000 字节，字符/属性交替（0xB8000 起） */
#define CGA_TEXT_COLS 80
#define CGA_TEXT_ROWS 25
#define CGA_TEXT_BYTES (CGA_TEXT_COLS * CGA_TEXT_ROWS * 2)

void cga_console_init(void);

/* 用显存内容刷新终端。vram 为 4000 字节（偶地址字符、奇地址属性）。
 * 内部保存上一帧快照，只发送变化的行；force=1 时全量重绘。
 * 返回实际发送的字节数估算（0 表示无变化）。 */
int cga_console_update(const uint8_t *vram, uint8_t cursor_row, uint8_t cursor_col,
                       int force);

/* 属性映射策略：0=忽略属性（纯字符）；1=反显/高亮映射为 ANSI；默认 1 */
void cga_console_set_attr_mode(int mode);

/* 是否在每帧后把硬件光标定位到 CGA 光标位置（默认 0，POST 阶段光标会干扰阅读） */
void cga_console_set_cursor_follow(int on);

#endif /* PCEM4_CGA_CONSOLE_H */
