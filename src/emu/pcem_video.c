/* PCem-M4: 视频层（PCem V17 video.c 的极简替代）
 *
 * 只服务 CGA 显卡：
 *   - BITMAP / buffer32 / fontdat（CGA 8x8 字模，来自 mda.rom 偏移 0x1800）
 *   - cgapal 调色板表（CGA 16 色 RGB）
 *   - video_blit_memtoscreen：CGA 每帧结束时 PCem 会调用；裸机版不画像素，
 *     改为在 pcem4_display_frame() 里直接把文本显存渲染到串口
 *   - 所有 EGA/VGA/SVGA 相关函数不提供（本配置只用 CGA）
 */
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "device.h"
#include "mem.h"
#include "video.h"
#include "vid_cga.h"

#include "uart.h"
#include "pcem_port.h"

BITMAP *screen = NULL;
BITMAP *buffer32 = NULL;

uint8_t fontdat[2048][8] = {{0}};
uint8_t fontdatm[2048][16] = {{0}};
uint32_t cgapal[16];

int video_res_x = 640, video_res_y = 200, video_bpp = 0;
int xsize = 640, ysize = 200;
int video_timing_read_b, video_timing_read_w, video_timing_read_l;
int video_timing_write_b, video_timing_write_w, video_timing_write_l;
void (*video_recalctimings)(void) = NULL;
void (*video_blit_memtoscreen_func)(int x, int y, int y1, int y2, int w, int h) = NULL;
uint32_t *video_15to32 = NULL, *video_16to32 = NULL;
int egareads = 0, egawrites = 0;
int fullchange = 0;
int changeframecount = 0;
int video_fullscreen = 0, video_fullscreen_scale = 0, video_fullscreen_first = 1;
int video_force_aspect_ration = 0;
int vid_disc_indicator = 0;
int readflash = 0;
int vid_resize = 0;
int vid_api = 0;
int winsizex = 640, winsizey = 400;
int window_w = 640, window_h = 400, window_x = 0, window_y = 0, window_remember = 0;
int start_in_fullscreen = 0;
int infocus = 1;
int emu_fps = 0, frames = 0, video_frames = 0, video_refresh_rate = 0;
int video_speed = -1;
float cpuclock = 0.0f;

extern const unsigned char pcem4_cga_font[2048];

void pcem4_video_load_font(void)
{
    int ch, row;
    /* mda.rom 0x1800 起是 256 字符 x 8 行（CGA 8x8） */
    for (ch = 0; ch < 256; ch++) {
        for (row = 0; row < 8; row++) {
            fontdat[ch][row] = pcem4_cga_font[ch * 8 + row];
        }
    }
}

BITMAP *create_bitmap(int w, int h)
{
    BITMAP *b;
    size_t line_array = (size_t)h * sizeof(uint8_t *);
    size_t data = (size_t)w * (size_t)h * sizeof(uint32_t);
    uint8_t **lines;
    uint8_t *dat;
    int y;
    b = (BITMAP *)malloc(sizeof(BITMAP) + line_array);
    if (!b) {
        return NULL;
    }
    dat = (uint8_t *)malloc(data);
    if (!dat) {
        free(b);
        return NULL;
    }
    memset(dat, 0, data);
    lines = (uint8_t **)((uint8_t *)b + sizeof(BITMAP));
    b->w = w;
    b->h = h;
    b->dat = dat;
    for (y = 0; y < h; y++) {
        lines[y] = dat + (size_t)y * (size_t)w * 4;
    }
    return b;
}

void destroy_bitmap(BITMAP *b)
{
    if (b) {
        free(b->dat);
        free(b);
    }
}

void hline(BITMAP *b, int x1, int y, int x2, int col)
{
    int x;
    uint32_t *line;
    if (!b || y < 0 || y >= b->h) {
        return;
    }
    if (x1 < 0) x1 = 0;
    if (x2 >= b->w) x2 = b->w - 1;
    line = (uint32_t *)b->line[y];
    for (x = x1; x <= x2; x++) {
        line[x] = (uint32_t)col;
    }
}

void cgapal_rebuild(int display_type, int contrast)
{
    static const uint32_t cga_rgb[16] = {
        0x000000, 0x0000AA, 0x00AA00, 0x00AAAA,
        0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
        0x555555, 0x5555FF, 0x55FF55, 0x55FFFF,
        0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF
    };
    int c;
    (void)contrast;
    for (c = 0; c < 16; c++) {
        cgapal[c] = cga_rgb[c];
    }
    (void)display_type;
}

/* CGA 每帧结束会调用，裸机版不在这里画 */
void video_blit_memtoscreen(int x, int y, int y1, int y2, int w, int h)
{
    (void)x; (void)y; (void)y1; (void)y2; (void)w; (void)h;
}

void video_wait_for_blit(void) {}
void video_wait_for_buffer(void) {}
void video_updatetiming(void) {}
void video_init(void)
{
    pcem4_video_load_font();
    cgapal_rebuild(DISPLAY_RGB, 0);
    device_add(&cga_device);
}

void initvideo(void)
{
    /* 帧缓冲直接使用 SDRAM 固定地址（1.5MB @ 0xD0400000），
     * 避免 newlib malloc 大块分配（在裸机堆上会卡住）。 */
    typedef struct {
        BITMAP b;
        uint8_t *lines[480];
    } FB_BITMAP;
    static FB_BITMAP s_bmp;
    int y;

    s_bmp.b.w = 800;
    s_bmp.b.h = 480;
    s_bmp.b.dat = (uint8_t *)PCEM4_FB_ADDR;
    for (y = 0; y < 480; y++) {
        s_bmp.b.line[y] = (uint8_t *)(PCEM4_FB_ADDR + (uint32_t)y * 800u * 4u);
    }
    buffer32 = &s_bmp.b;
    screen = buffer32;
}

void closevideo(void)
{
    destroy_bitmap(buffer32);
    buffer32 = NULL;
    screen = NULL;
}

/* ---- 其余 video.c 接口（本配置不会用到，但保持链接完整） ---- */
int video_card_available(int card) { (void)card; return (card == GFX_CGA); }
char *video_card_getname(int card) { (void)card; return "CGA"; }
struct device_t *video_card_getdevice(int card, int romset) { (void)card; (void)romset; return &cga_device; }
int video_card_has_config(int card, int romset) { (void)card; (void)romset; return 1; }
int video_card_getid(char *s) { (void)s; return GFX_CGA; }
int video_old_to_new(int card) { return card; }
int video_new_to_old(int card) { return card; }
char *video_get_internal_name(int card) { (void)card; return "cga"; }
int video_get_video_from_internal_name(char *s) { (void)s; return GFX_CGA; }
int video_is_mda(void) { return 0; }
int video_is_cga(void) { return 1; }
int video_is_ega_vga(void) { return 0; }

void loadfont(char *s, fontformat_t format) { (void)s; (void)format; }
