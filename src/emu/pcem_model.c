/* PCem-M4: 机型表与初始化链（PCem V17 model.c 的单机型精简版）
 *
 * 只保留一种机型：ami386dx（AMI 386DX clone + OPTi 82C495 SX）。
 * 初始化链照抄 PCem：
 *   model_init → at_opti495_init → at_init → common_init
 * 其中 FDC/LPT/串口/Gameport 用桩（无设备）。
 */
#include <string.h>

#include "ibm.h"
#include "config.h"
#include "cpu.h"
#include "model.h"
#include "device.h"
#include "mem.h"
#include "nmi.h"
#include "pic.h"
#include "pit.h"
#include "dma.h"
#include "lpt.h"
#include "serial.h"
#include "fdc.h"
#include "keyboard.h"
#include "keyboard_at.h"
#include "nvr.h"
#include "opti495.h"
#include "uart.h"
#include "nvr.h"

void at_opti495_init(void);

MODEL models[] = {
    {"[386DX] AMI 386DX clone",
     ROM_AMI386DX_OPTI495,
     "ami386dx",
     {{"Intel", cpus_i386DX}, {"AMD", cpus_Am386DX}, {"Cyrix", cpus_486DLC}},
     MODEL_GFX_NONE | MODEL_AT | MODEL_HAS_IDE,
     1, 256, 1,
     at_opti495_init,
     NULL},
    {"", -1, "", {{"", NULL}, {"", NULL}, {"", NULL}}, 0, 0, 0, 0, NULL, NULL},
};

int model = 0;
int romset = ROM_AMI386DX_OPTI495;

int model_count(void)
{
    return (int)(sizeof(models) / sizeof(MODEL)) - 1;
}

int model_getromset(void)
{
    return models[model].id;
}

int model_getromset_from_model(int m)
{
    return models[m].id;
}

int model_getmodel(int rs)
{
    int c = 0;
    while (models[c].id != -1) {
        if (models[c].id == rs) {
            return c;
        }
        c++;
    }
    return 0;
}

char *model_getname(void)
{
    return models[model].name;
}

device_t *model_getdevice(int m)
{
    return models[m].device;
}

char *model_get_internal_name(void)
{
    return models[model].internal_name;
}

int model_get_model_from_internal_name(char *s)
{
    int c = 0;
    while (models[c].id != -1) {
        if (!strcmp(models[c].internal_name, s)) {
            return c;
        }
        c++;
    }
    return 0;
}

int model_has_fixed_gfx(int m)
{
    int gfx_flags = models[m].flags & MODEL_GFX_MASK;
    return (gfx_flags == MODEL_GFX_FIXED);
}

int model_has_optional_gfx(int m)
{
    int gfx_flags = models[m].flags & MODEL_GFX_MASK;
    return (gfx_flags == MODEL_GFX_DISABLE_HW || gfx_flags == MODEL_GFX_DISABLE_SW);
}

extern device_t gameport_device;

void common_init(void)
{
    dma_init();
    fdc_add();
    lpt_init();
    pic_init();
    pit_init();
    serial1_init(0x3f8, 4, 1);
    serial2_init(0x2f8, 3, 1);
}

void at_init(void)
{
    AT = 1;
    common_init();
    mem_add_bios();
    pit_set_out_func(&pit, 1, pit_refresh_timer_at);
    dma16_init();
    keyboard_at_init();
    device_add(&nvr_device);
    pic2_init();
    device_add(&gameport_device);
    nmi_mask = 0;
}

void at_opti495_init(void)
{
    at_init();
    opti495_init();
}

void model_init(void)
{
    pclog("Initting as %s\n", model_getname());
    AMSTRAD = AT = PCI = TANDY = MCA = 0;
    models[model].init();
    if (models[model].device) {
        device_add(models[model].device);
    }
}
