/* PCem-M4: CMOS/RTC（PCem V17 nvr.c 的内存版精简实现）
 *
 * - 端口 0x70 地址/NMI mask，0x71 数据（兼容 AT 主板）
 * - 上电时载入嵌入的出厂 CMOS 默认值（128B），BIOS 不会报 CMOS 校验错误
 * - 1 秒节拍更新 RTC 秒/分/时/日/月/年（BCD），日期从 1992-06-06 开始
 * - 不落盘：savenvr/loadnvr 为空操作（CMOS 修改不持久化）
 */
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "device.h"
#include "io.h"
#include "nvr.h"
#include "nmi.h"
#include "model.h"
#include "pic.h"
#include "timer.h"
#include "x86.h"
#include "cpu.h"

#include "pcem_port.h"

extern const unsigned char pcem4_nvr_default[128];

/* MC146818 寄存器 */
#define RTC_SECONDS   0x00
#define RTC_SECALARM  0x01
#define RTC_MINUTES   0x02
#define RTC_MINALARM  0x03
#define RTC_HOURS     0x04
#define RTC_HOURALARM 0x05
#define RTC_DOW       0x06
#define RTC_DAY       0x07
#define RTC_MONTH     0x08
#define RTC_YEAR      0x09
#define RTC_REGA      0x0A
#define RTC_REGB      0x0B
#define RTC_REGC      0x0C
#define RTC_REGD      0x0D
#define RTC_CENTURY   0x32

#define RTC_UIP 0x80
#define RTC_RS  0x0F
#define RTC_SET 0x80
#define RTC_PIE 0x40
#define RTC_AIE 0x20
#define RTC_UIE 0x10
#define RTC_DM  0x04
#define RTC_24H 0x02
#define RTC_IRQF 0x80
#define RTC_PF 0x40
#define RTC_AF 0x20
#define RTC_UF 0x10
#define RTC_VRT 0x80

#define ISA_CYCLES(x) ((x) * isa_cycles)

uint8_t nvrram[128];
int nvrmask = 127;
int nvraddr;
int nvr_dosave = 0;
int enable_sync = 1;
int oldromset = 0;
int nvr_update_status = 0;

typedef struct {
    pc_timer_t onesec_timer;
    int onesec_cnt;
} nvr_t;

static nvr_t nvr_state;

static uint8_t to_bcd(int v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

static int from_bcd(uint8_t v)
{
    return ((v >> 4) * 10) + (v & 0x0F);
}

/* 秒/分/时/日/月/年 递增（简化，二进制与 BCD 都按 BCD 处理，出厂 CMOS 是 BCD） */
static void nvr_rtc_tick(void)
{
    int sec = from_bcd(nvrram[RTC_SECONDS]);
    int min = from_bcd(nvrram[RTC_MINUTES]);
    int hour = from_bcd(nvrram[RTC_HOURS] & 0x7F);
    int day = from_bcd(nvrram[RTC_DAY]);
    int mon = from_bcd(nvrram[RTC_MONTH]);
    int year = from_bcd(nvrram[RTC_YEAR]);
    int century = from_bcd(nvrram[RTC_CENTURY]);
    int dow = from_bcd(nvrram[RTC_DOW]);

    sec++;
    if (sec >= 60) {
        sec = 0;
        min++;
        if (min >= 60) {
            min = 0;
            hour++;
            if (hour >= 24) {
                hour = 0;
                dow = (dow % 7) + 1;
                day++;
                if (day > 31) {
                    day = 1;
                    mon++;
                    if (mon > 12) {
                        mon = 1;
                        year++;
                        if (year >= 100) {
                            year = 0;
                            century++;
                        }
                    }
                }
            }
        }
    }
    nvrram[RTC_SECONDS] = to_bcd(sec);
    nvrram[RTC_MINUTES] = to_bcd(min);
    nvrram[RTC_HOURS] = (uint8_t)((nvrram[RTC_HOURS] & 0x80) | to_bcd(hour));
    nvrram[RTC_DAY] = to_bcd(day);
    nvrram[RTC_MONTH] = to_bcd(mon);
    nvrram[RTC_YEAR] = to_bcd(year);
    nvrram[RTC_CENTURY] = to_bcd(century);
    nvrram[RTC_DOW] = to_bcd(dow);
}

static void nvr_onesec(void *p)
{
    nvr_t *nvr = (nvr_t *)p;

    nvr->onesec_cnt++;
    if (nvr->onesec_cnt >= 100) {
        if (!(nvrram[RTC_REGB] & RTC_SET)) {
            /* MC146818 更新周期：UIP 置位期间时间寄存器不稳定。
             * 原 PCem 用 update_end 定时器清除；这里简化为一帧内立即结束，
             * 避免 BIOS 等待 UIP 清除超时后报 "CMOS time & date not set"。 */
            nvr_update_status = RTC_UIP;
            nvr_rtc_tick();
            nvr_update_status = 0;
        }
        nvr->onesec_cnt = 0;
    }
    timer_advance_u64(&nvr->onesec_timer, (uint64_t)(10000 * TIMER_USEC));
}

static void writenvr(uint16_t addr, uint8_t val, void *p)
{
    nvr_t *nvr = (nvr_t *)p;
    int old;

    cycles -= ISA_CYCLES(8);
    if (addr & 1) {
        if (nvraddr == RTC_REGC || nvraddr == RTC_REGD) {
            return;
        }
        if (nvraddr > RTC_REGD && nvrram[nvraddr] != val) {
            nvr_dosave = 1;
        }
        old = nvrram[nvraddr];
        nvrram[nvraddr] = val;

        if (nvraddr == RTC_REGA) {
            /* 周期中断速率暂不实现 */
            (void)old;
        } else if (nvraddr == RTC_REGB) {
            if (((old ^ val) & RTC_SET) && (val & RTC_SET)) {
                nvrram[RTC_REGA] &= (uint8_t)~RTC_UIP;
                nvrram[RTC_REGB] &= (uint8_t)~RTC_UIE;
            }
        }
    } else {
        nvraddr = val & nvrmask;
        if (!(models[model].flags & (MODEL_MCA | MODEL_AMSTRAD))) {
            nmi_mask = (uint8_t)(~val & 0x80);
        }
    }
}

static uint8_t readnvr(uint16_t addr, void *p)
{
    uint8_t temp;

    (void)p;
    cycles -= ISA_CYCLES(8);
    if (addr & 1) {
        if (nvraddr == RTC_REGA) {
            return (uint8_t)((nvrram[RTC_REGA] & 0x7F) | nvr_update_status);
        }
        if (nvraddr == RTC_REGD) {
            nvrram[RTC_REGD] |= RTC_VRT;
        }
        if (nvraddr == RTC_REGC) {
            picintc(0x100);
            temp = nvrram[RTC_REGC];
            nvrram[RTC_REGC] = 0;
            return temp;
        }
        return nvrram[nvraddr];
    }
    return (uint8_t)nvraddr;
}

void loadnvr(void)
{
    int i;
    unsigned int sum = 0;

    memcpy(nvrram, pcem4_nvr_default, 128);
    nvrmask = 127;
    nvr_update_status = 0;
    oldromset = romset;

    /* 按本机实际配置修正 CMOS，避免 POST 报 "CMOS display type/memory size mismatch"：
     *   0x14 bit4-5 = 10  -> CGA 80x25
     *   0x15/0x16         -> base memory 640KB
     *   0x17/0x18         -> extended memory 0KB（1MB 配置没有 1MB 以上 RAM）
     *   0x10              -> 软驱 A/B 类型 = 无
     *   0x19/0x1A         -> 硬盘 C/D 类型 = 无
     * 然后重算 0x10..0x2D 的校验和写入 0x2E/0x2F。 */
    nvrram[0x14] = (uint8_t)((nvrram[0x14] & (uint8_t)~0x30) | 0x20 | 0x01);
    nvrram[0x15] = 0x80;
    nvrram[0x16] = 0x02;
    nvrram[0x17] = 0x00;
    nvrram[0x18] = 0x00;
    nvrram[0x10] = 0x40;   /* 软驱 A: 1.44MB 3.5" */
    nvrram[0x19] = 0x00;
    nvrram[0x1A] = 0x00;
    nvrram[0x1B] = 0x00;
    nvrram[0x1C] = 0x00;
    for (i = 0x10; i <= 0x2D; i++) {
        sum += nvrram[i];
    }
    /* AMI 386 BIOS：0x2E 存校验和高字节、0x2F 存低字节（已用原 nvr 反推验证） */
    nvrram[0x2E] = (uint8_t)((sum >> 8) & 0xFF);
    nvrram[0x2F] = (uint8_t)(sum & 0xFF);
}

void savenvr(void) {}

FILE *nvrfopen(char *fn, char *mode)
{
    (void)fn;
    (void)mode;
    return NULL;
}

void getnvrtime(void) {}

static void nvr_speed_changed(void *p)
{
    (void)p;
}

static void *nvr_init(void)
{
    nvr_t *nvr = &nvr_state;

    memset(nvr, 0, sizeof(*nvr));
    loadnvr();

    io_sethandler(0x0070, 0x0002, readnvr, NULL, NULL, writenvr, NULL, NULL, nvr);
    timer_add(&nvr->onesec_timer, nvr_onesec, nvr, 1);
    return nvr;
}

static void nvr_close(void *p)
{
    (void)p;
}

device_t nvr_device = {
    "Motorola MC146818 RTC",
    0,
    nvr_init,
    nvr_close,
    NULL,
    nvr_speed_changed,
    NULL,
    NULL,
    NULL
};
