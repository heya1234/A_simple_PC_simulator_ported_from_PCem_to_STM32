/* PCem-M4: 平台适配层（宿主依赖的裸机替身）
 *
 * 提供 PCem 源码引用、但原实现依赖 PC 宿主环境的符号：
 *   日志/致命错误、配置系统、路径系统、线程/事件、PC 喇叭、键位状态、
 *   全局计数器、newlib 系统调用桩。
 * 视频相关的全局变量在 pcem_video.c；IO 在 pcem_io.c；
 * nmi/output/ins 等由 808x.c 定义。
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "config.h"
#include "cpu.h"
#include "device.h"
#include "paths.h"
#include "keyboard.h"
#include "sound_speaker.h"
#include "thread.h"

#include "uart.h"
#include "pcem_port.h"

/* ---- 机型全局标志（PCem 中定义在 pc.c） ---- */
int AT = 0;
int MCA = 0;
int PCI = 0;
int TANDY = 0;
int AMSTRAD = 0;
int insc = 0;
int cycles_lost = 0;

/* ---- 键位状态（PCem 中定义在 wx-sdl2-keyboard.c，下标=PC set1 扫描码） ---- */
uint8_t pcem_key[272];

/* ---- 键盘/鼠标辅助 ---- */
int mouse_scan = 0;
int keybsenddelay = 0;

/* ---- PC 喇叭（无声卡配置，全部空实现） ---- */
int speaker_enable = 0, was_speaker_enable = 0, speaker_gated = 0;
int speaker_mute = 0;
int ppispeakon = 0;
int gated = 0, speakval = 0, speakon = 0;

void speaker_update(void) {}
void speaker_init(void) {}

/* ---- 配置系统：裸机版没有配置文件，全部返回默认值 ---- */
char config_file_default[256] = "PC.cfg";
char config_name[256] = "PC";
int config_override = 0;

float config_get_float(int is_global, char *head, char *name, float def)
{
    (void)is_global; (void)head; (void)name;
    return def;
}

int config_get_int(int is_global, char *head, char *name, int def)
{
    (void)is_global; (void)head; (void)name;
    return def;
}

char *config_get_string(int is_global, char *head, char *name, char *def)
{
    (void)is_global; (void)head; (void)name;
    return def;
}

void config_set_float(int is_global, char *head, char *name, float val)
{
    (void)is_global; (void)head; (void)name; (void)val;
}

void config_set_int(int is_global, char *head, char *name, int val)
{
    (void)is_global; (void)head; (void)name; (void)val;
}

void config_set_string(int is_global, char *head, char *name, char *val)
{
    (void)is_global; (void)head; (void)name; (void)val;
}

int config_free_section(int is_global, char *head)
{
    (void)is_global; (void)head;
    return 0;
}

void add_config_callback(void (*loadconfig)(), void (*saveconfig)(), void (*onloaded)())
{
    (void)loadconfig; (void)saveconfig; (void)onloaded;
}

char *get_filename(char *s)
{
    char *p = strrchr(s, '\\');
    if (!p) p = strrchr(s, '/');
    return p ? p + 1 : s;
}

void append_filename(char *dest, char *s1, char *s2, int size)
{
    strncpy(dest, s1, (size_t)size - 1);
    dest[size - 1] = 0;
    strncat(dest, s2, (size_t)size - (size_t)strlen(dest) - 1);
}

void append_slash(char *s, int size)
{
    if (!s[0] || s[strlen(s) - 1] != '\\') {
        strncat(s, "\\", (size_t)size - (size_t)strlen(s) - 1);
    }
}

void put_backslash(char *s)
{
    size_t n = strlen(s);
    if (n && s[n - 1] != '\\') {
        s[n] = '\\';
        s[n + 1] = 0;
    }
}

char *get_extension(char *s)
{
    return strrchr(s, '.') ? strrchr(s, '.') + 1 : NULL;
}

void config_load(int is_global, char *fn) { (void)is_global; (void)fn; }
void config_save(int is_global, char *fn) { (void)is_global; (void)fn; }
void config_dump(int is_global) { (void)is_global; }
void config_free(int is_global) { (void)is_global; }
void loadconfig(char *fn) { (void)fn; }
void saveconfig(char *fn) { (void)fn; }
void saveconfig_global_only(void) {}

/* ---- 路径系统 ---- */
char pcem_path[512] = "";
char configs_path[512] = "";
char nvr_path[512] = "";
char logs_path[512] = "";
char screenshots_path[512] = "";
int num_roms_paths = 0;

void get_pcem_path(char *s, int size) { s[0] = 0; (void)size; }
char get_path_separator(void) { return '\\'; }
void paths_init(void) {}
int dir_exists(char *path) { (void)path; return 0; }
int get_roms_path(int p, char *s, int size) { s[0] = 0; (void)p; (void)size; return 0; }
void set_default_roms_paths(char *s) { (void)s; }
void set_default_nvr_path(char *s) { (void)s; }
void set_default_logs_path(char *s) { (void)s; }
void set_default_configs_path(char *s) { (void)s; }
void set_default_screenshots_path(char *s) { (void)s; }
void set_roms_paths(char *path) { (void)path; }
void set_nvr_path(char *s) { (void)s; }
void set_logs_path(char *s) { (void)s; }
void set_configs_path(char *s) { (void)s; }
void set_screenshots_path(char *s) { (void)s; }

/* ---- 线程/事件：裸机单线程，全部降级为同步空操作 ---- */
static int thread_dummy_storage;

thread_t *thread_create(void (*thread_rout)(void *param), void *param)
{
    (void)thread_rout; (void)param;
    return (thread_t *)&thread_dummy_storage;
}
void thread_kill(thread_t *handle) { (void)handle; }
event_t *thread_create_event(void) { return (event_t *)&thread_dummy_storage; }
void thread_set_event(event_t *event) { (void)event; }
void thread_reset_event(event_t *event) { (void)event; }
int thread_wait_event(event_t *event, int timeout) { (void)event; (void)timeout; return 0; }
void thread_destroy_event(event_t *event) { (void)event; }
mutex_t *thread_create_mutex(void) { return (mutex_t *)&thread_dummy_storage; }
void thread_lock_mutex(mutex_t *mutex) { (void)mutex; }
void thread_unlock_mutex(mutex_t *mutex) { (void)mutex; }
void thread_destroy_mutex(mutex_t *mutex) { (void)mutex; }
void thread_sleep(int t) { (void)t; }

/* ---- 显示/窗口桩（视频全局变量在 pcem_video.c） ---- */
void startblit(void) {}
void endblit(void) {}
void set_window_title(const char *s) { (void)s; }
void updatewindowsize(int x, int y) { (void)x; (void)y; }
void onesec(void) {}
void speedchanged(void) {}

/* ---- 声音桩 ---- */
void sound_speed_changed(void) {}
void sound_reset(void) {}
void ps2_cache_clean(void) {}

/* ---- 日志：输出到串口 ---- */
#ifndef PCEM4_LOG_ENABLE
#define PCEM4_LOG_ENABLE 0
#endif

void pclog(const char *format, ...)
{
#if PCEM4_LOG_ENABLE
    va_list ap;
    char buf[192];
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    uart_printf("[pcem] %s", buf);
#else
    (void)format;
#endif
}

void warning(const char *format, ...)
{
    va_list ap;
    char buf[192];
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    uart_printf("[warn] %s", buf);
}

void fatal(const char *format, ...)
{
    va_list ap;
    char buf[192];
    va_start(ap, format);
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    uart_printf("\n[fatal] %s\n", buf);
    for (;;) {
    }
}

/* ---- newlib 系统调用桩（不使用 nosys specs，堆由 pcem_heap.c 提供） ---- */
int _close(int fd) { (void)fd; return -1; }
int _lseek(int fd, int ptr, int dir) { (void)fd; (void)ptr; (void)dir; return -1; }
int _read(int fd, char *buf, int len) { (void)fd; (void)buf; (void)len; return 0; }
int _write(int fd, const char *buf, int len)
{
    int i;
    (void)fd;
    for (i = 0; i < len; i++) {
        uart_putc(buf[i]);
    }
    return len;
}
int _fstat(int fd, void *st) { (void)fd; (void)st; return -1; }
int _isatty(int fd) { (void)fd; return 1; }
int _open(const char *name, int flags, int mode) { (void)name; (void)flags; (void)mode; return -1; }
int _kill(int pid, int sig) { (void)pid; (void)sig; return -1; }
int _getpid(void) { return 1; }
void _exit(int code) { (void)code; for (;;) {} }
int _gettimeofday(void *tv, void *tz) { (void)tv; (void)tz; return -1; }
