/* PCem-M4: 软盘镜像层（替代 PCem V17 的 disc.c + disc_img.c）
 *
 * 镜像常驻 SDRAM（PCEM4_IMG_ADDR），按 1.44MB / 3.5" HD 几何（80 道 x 2 面 x 18 扇区 x 512B）
 * 直接以零拷贝方式把当前磁道扇区注册进 disc_sector 的磁道表：
 *   FDC 状态机（fdc.c）→ disc_readsector → disc_sector_readsector → 从镜像取数据 → fdc_data
 * 写操作不落盘（镜像只读语义：写请求返回 not found）。
 */
#include "ibm.h"
#include "disc.h"
#include "disc_sector.h"
#include "fdc.h"
#include "fdd.h"
#include "timer.h"

#include "pcem_port.h"

#define MEMDISK_SPT          18
#define MEMDISK_HEADS        2
#define MEMDISK_TRACKS       80
#define MEMDISK_SECTOR_SIZE  512
#define MEMDISK_BITCELL_HD   4000   /* 500 kbps @300rpm，PCem 的 bitcell 单位 */

int disc_drivesel = 0;
pc_timer_t disc_poll_timer;

int disc_track[2];
int writeprot[2], fwriteprot[2];

DRIVE drives[2];
int drive_type[2];

int curdrive = 0;

int defaultwriteprot = 0;

int drive_empty[2] = {1, 1};
int disc_changed[2];

int motorspin;
int motoron;

int disc_notfound = 0;
static int disc_period = 32;

static uint8_t *s_img;
static uint32_t s_img_len;
static int s_img_attached;

static void memdisk_seek(int drive, int track);
static void memdisk_readsector(int drive, int sector, int track, int side, int density, int sector_size);

static void memdisk_readsector(int drive, int sector, int track, int side, int density, int sector_size)
{
    disc_sector_readsector(drive, sector, track, side, density, sector_size);
}

static int memdisk_hole(int drive)
{
    (void)drive;
    return 1;   /* high density medium */
}

void memdisk_attach(uint8_t *img, uint32_t len)
{
    if (!img || len < 512) {
        return;
    }
    s_img = img;
    s_img_len = len;
    s_img_attached = 1;

    drive_empty[0] = 0;
    disc_changed[0] = 1;
    disc_track[0] = 0;
    drives[0].seek = memdisk_seek;
    drives[0].readsector = memdisk_readsector;
    drives[0].writesector = NULL;            /* 只读 */
    drives[0].readaddress = disc_sector_readaddress;
    drives[0].format = NULL;
    drives[0].hole = memdisk_hole;
    drives[0].poll = disc_sector_poll;

    fdd_set_type(0, 5);                       /* 3.5" HD 1.44MB */
    fdd_disc_changed(0);
}

int memdisk_attached(void)
{
    return s_img_attached;
}

static void memdisk_seek(int drive, int track)
{
    int side, sector;
    uint32_t base;

    disc_track[drive] = track;
    disc_sector_reset(drive, 0);
    disc_sector_reset(drive, 1);
    if (!s_img_attached) {
        return;
    }
    if (track < 0) {
        track = 0;
    }
    if (track >= MEMDISK_TRACKS) {
        track = MEMDISK_TRACKS - 1;
    }
    for (side = 0; side < MEMDISK_HEADS; side++) {
        base = ((uint32_t)(track * MEMDISK_HEADS + side) * MEMDISK_SPT) * MEMDISK_SECTOR_SIZE;
        for (sector = 0; sector < MEMDISK_SPT; sector++) {
            uint8_t *data = s_img + base + (uint32_t)sector * MEMDISK_SECTOR_SIZE;
            if ((uint32_t)(data - s_img) + MEMDISK_SECTOR_SIZE > s_img_len) {
                data = s_img;   /* 超界时退化为 0 扇区内容，避免越界指针 */
            }
            disc_sector_add(drive, side, (uint8_t)track, (uint8_t)side,
                            (uint8_t)(sector + 1), 2, MEMDISK_BITCELL_HD, data);
        }
    }
}

int disc_get_bitcell_period(int rate)
{
    int bit_rate = 0;

    switch (rate) {
    case 0: bit_rate = 500; break;   /* high density */
    case 1: bit_rate = 300; break;   /* double density (360rpm) */
    case 2: bit_rate = 250; break;   /* double density */
    case 3: bit_rate = 1000; break;  /* extended density */
    default: break;
    }
    return 1000000 / bit_rate * 2;
}

void disc_set_rate(int drive, int drvden, int rate)
{
    (void)drive;
    (void)drvden;
    switch (rate) {
    case 0: disc_period = 16; break;
    case 1: disc_period = 26; break;
    case 2: disc_period = 32; break;
    case 3: disc_period = 8; break;
    default: break;
    }
}

static void disc_poll_cb(void *p)
{
    (void)p;
    disc_poll();
}

void disc_poll(void)
{
    timer_advance_u64(&disc_poll_timer, disc_period * TIMER_USEC);

    if (disc_drivesel < 2 && drives[disc_drivesel].poll) {
        drives[disc_drivesel].poll();
    }
    if (disc_notfound) {
        disc_notfound--;
        if (!disc_notfound) {
            fdc_notfound(FDC_STATUS_AM_NOT_FOUND);
        }
    }
}

int disc_hole(int drive)
{
    drive ^= fdd_swap;
    if (drive < 2 && drives[drive].hole) {
        return drives[drive].hole(drive);
    }
    return 0;
}

void disc_reset(void)
{
    int drive;

    curdrive = 0;
    disc_period = 32;
    timer_add(&disc_poll_timer, disc_poll_cb, NULL, 0);

    for (drive = 0; drive < 2; drive++) {
        drive_empty[drive] = 1;
        drives[drive].hole = NULL;
        drives[drive].poll = NULL;
        drives[drive].seek = NULL;
        drives[drive].readsector = NULL;
        drives[drive].writesector = NULL;
        drives[drive].readaddress = NULL;
        drives[drive].format = NULL;
    }
}

void disc_init(void)
{
    disc_reset();
}

void disc_seek(int drive, int track)
{
    if (drive < 2 && drives[drive].seek) {
        drives[drive].seek(drive, track);
    }
}

void disc_readsector(int drive, int sector, int track, int side, int density, int sector_size)
{
    drive ^= fdd_swap;
    if (drive < 2 && drives[drive].readsector) {
        drives[drive].readsector(drive, sector, track, side, density, sector_size);
    } else {
        disc_notfound = 1000;
    }
}

void disc_writesector(int drive, int sector, int track, int side, int density, int sector_size)
{
    drive ^= fdd_swap;
    if (drive < 2 && drives[drive].writesector) {
        drives[drive].writesector(drive, sector, track, side, density, sector_size);
    } else {
        disc_notfound = 1000;
    }
}

void disc_readaddress(int drive, int track, int side, int density)
{
    drive ^= fdd_swap;
    if (drive < 2 && drives[drive].readaddress) {
        drives[drive].readaddress(drive, track, side, density);
    }
}

void disc_format(int drive, int track, int side, int density, uint8_t fill)
{
    drive ^= fdd_swap;
    if (drive < 2 && drives[drive].format) {
        drives[drive].format(drive, track, side, density, fill);
    } else {
        disc_notfound = 1000;
    }
}

void disc_stop(int drive)
{
    drive ^= fdd_swap;
    if (drive < 2 && drives[drive].stop) {
        drives[drive].stop(drive);
    }
}

void disc_set_drivesel(int drive)
{
    disc_drivesel = drive ^ fdd_swap;
}

void disc_set_motor_enable(int motor_enable)
{
    if (motor_enable && !motoron) {
        timer_set_delay_u64(&disc_poll_timer, disc_period * TIMER_USEC);
    } else if (!motor_enable) {
        timer_disable(&disc_poll_timer);
    }
    motoron = motor_enable;
}

int disc_empty(int drive)
{
    drive ^= fdd_swap;
    if (drive < 2) {
        return drive_empty[drive];
    }
    return 1;
}

void disc_load(int drive, char *fn)
{
    (void)drive;
    (void)fn;
}

void disc_close(int drive)
{
    (void)drive;
}
