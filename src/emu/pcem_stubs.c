/* PCem-M4: 无盘/无声卡配置下的设备桩
 *
 * 本配置：无软盘、无硬盘、无串口外设、无打印机、无手柄、无声卡。
 * 这些设备在 PCem 中都有真实实现，但裸机版不需要；BIOS 探测这些端口时
 * 返回 0xFF（无设备）即可。FDC 的 7 个端口保留最小响应，避免 POST 卡在
 * 软驱检测太长时间。
 */
#include <string.h>

#include "ibm.h"
#include "device.h"
#include "fdc.h"
#include "lpt.h"
#include "serial.h"
#include "ide.h"
#include "gameport.h"
#include "codegen.h"
#include "x86_ops.h"

/* ---- 并口（无打印机） ---- */
void lpt_init(void) {}
void lpt1_init(uint16_t port) { (void)port; }
void lpt1_remove(void) {}
void lpt2_init(uint16_t port) { (void)port; }
void lpt2_remove(void) {}
void lpt2_remove_ams(void) {}
void lpt1_device_init(void) {}
void lpt1_device_close(void) {}
void lpt1_write(uint16_t port, uint8_t val, void *priv) { (void)port; (void)val; (void)priv; }
uint8_t lpt1_read(uint16_t port, void *priv) { (void)port; (void)priv; return 0xFF; }
char lpt1_device_name[16] = "none";

/* ---- 串口（无外设） ---- */
void serial1_init(uint16_t addr, int irq, int has_fifo)
{
    (void)addr; (void)irq; (void)has_fifo;
}
void serial2_init(uint16_t addr, int irq, int has_fifo)
{
    (void)addr; (void)irq; (void)has_fifo;
}
void serial1_set(uint16_t addr, int irq) { (void)addr; (void)irq; }
void serial2_set(uint16_t addr, int irq) { (void)addr; (void)irq; }
void serial1_set_has_fifo(int has_fifo) { (void)has_fifo; }
void serial2_set_has_fifo(int has_fifo) { (void)has_fifo; }
void serial1_remove(void) {}
void serial2_remove(void) {}
void serial_reset(void) {}

/* ---- 手柄（无） ---- */
static device_t gameport_dummy_device = {
    "Gameport", DEVICE_AT, NULL, NULL, NULL, NULL, NULL, NULL, NULL
};
device_t gameport_device = {
    "Gameport", DEVICE_AT, NULL, NULL, NULL, NULL, NULL, NULL, NULL
};
device_t gameport_201_device = {
    "Gameport 201", DEVICE_AT, NULL, NULL, NULL, NULL, NULL, NULL, NULL
};
int joystick_type = 0;
int joystick_get_max_joysticks(int joystick) { (void)joystick; return 0; }
int joystick_get_axis_count(int joystick) { (void)joystick; return 0; }
int joystick_get_button_count(int joystick) { (void)joystick; return 0; }
int joystick_get_pov_count(int joystick) { (void)joystick; return 0; }
void gameport_update_joystick_type(void) {}

/* ---- IDE（无盘）：只提供空实现，避免链接错误 ---- */
void resetide(void) {}
void ide_pri_enable(void) {}
void ide_sec_enable(void) {}
void ide_pri_disable(void) {}
void ide_sec_disable(void) {}
void ide_reset_devices(void) {}
void ide_set_bus_master(int (*read_data)(int channel, uint8_t *data, int size, void *p),
                        int (*write_data)(int channel, uint8_t *data, int size, void *p),
                        void (*set_irq)(int channel, void *p), void *p)
{
    (void)read_data; (void)write_data; (void)set_irq; (void)p;
}
void writeide(int ide_board, uint16_t addr, uint8_t val) { (void)ide_board; (void)addr; (void)val; }
void writeidew(int ide_board, uint16_t val) { (void)ide_board; (void)val; }
uint8_t readide(int ide_board, uint16_t addr) { (void)ide_board; (void)addr; return 0xFF; }
uint16_t readidew(int ide_board) { (void)ide_board; return 0xFFFF; }
void callbackide(int ide_board) { (void)ide_board; }
void ide_irq_raise(struct IDE *ide) { (void)ide; }
uint32_t atapi_get_cd_channel(int channel) { (void)channel; return 0; }
uint32_t atapi_get_cd_volume(int channel) { (void)channel; return 0; }

/* ---- CGA 复合视频（本配置 display_type=RGB，不启用组合视频） ---- */
void update_cga16_color(uint8_t cgamode) { (void)cgamode; }
void cga_comp_init(int revision) { (void)revision; }
uint8_t *Composite_Process(uint8_t cgamode, uint8_t border, uint32_t blocks, uint8_t *TempLine)
{
    (void)cgamode; (void)border; (void)blocks;
    return TempLine;
}

/* ---- dynarec opcode 表（本移植不用动态重编译，但 cpu.c 的 x86_setopcodes 会引用） ----
 * 这些表放在 SDRAM（链接脚本 .sdram_bss），只占空间不产生代码。 */
OpFn dynarec_ops_286[1024] = {0};
OpFn dynarec_ops_286_0f[1024] = {0};
OpFn dynarec_ops_386[1024] = {0};
OpFn dynarec_ops_386_0f[1024] = {0};
OpFn dynarec_ops_winchip_0f[1024] = {0};
OpFn dynarec_ops_winchip2_0f[1024] = {0};
OpFn dynarec_ops_pentium_0f[1024] = {0};
OpFn dynarec_ops_pentiummmx_0f[1024] = {0};
OpFn dynarec_ops_pentiumpro_0f[1024] = {0};
OpFn dynarec_ops_pentium2_0f[1024] = {0};
OpFn dynarec_ops_c6x86_0f[1024] = {0};
OpFn dynarec_ops_c6x86mx_0f[1024] = {0};
OpFn dynarec_ops_fpu_d8_a16[32] = {0};
OpFn dynarec_ops_fpu_d8_a32[32] = {0};
OpFn dynarec_ops_fpu_d9_a16[256] = {0};
OpFn dynarec_ops_fpu_d9_a32[256] = {0};
OpFn dynarec_ops_fpu_da_a16[256] = {0};
OpFn dynarec_ops_fpu_da_a32[256] = {0};
OpFn dynarec_ops_fpu_db_a16[256] = {0};
OpFn dynarec_ops_fpu_db_a32[256] = {0};
OpFn dynarec_ops_fpu_dc_a16[32] = {0};
OpFn dynarec_ops_fpu_dc_a32[32] = {0};
OpFn dynarec_ops_fpu_dd_a16[256] = {0};
OpFn dynarec_ops_fpu_dd_a32[256] = {0};
OpFn dynarec_ops_fpu_de_a16[256] = {0};
OpFn dynarec_ops_fpu_de_a32[256] = {0};
OpFn dynarec_ops_fpu_df_a16[256] = {0};
OpFn dynarec_ops_fpu_df_a32[256] = {0};
OpFn dynarec_ops_nofpu_a16[256] = {0};
OpFn dynarec_ops_nofpu_a32[256] = {0};
OpFn dynarec_ops_fpu_686_da_a16[256] = {0};
OpFn dynarec_ops_fpu_686_da_a32[256] = {0};
OpFn dynarec_ops_fpu_686_db_a16[256] = {0};
OpFn dynarec_ops_fpu_686_db_a32[256] = {0};
OpFn dynarec_ops_fpu_686_df_a16[256] = {0};
OpFn dynarec_ops_fpu_686_df_a32[256] = {0};
OpFn dynarec_ops_REPE[1024] = {0};
OpFn dynarec_ops_REPNE[1024] = {0};
OpFn dynarec_ops_3DNOW[256] = {0};

/* ---- codegen timing 桩 ---- */
codegen_timing_t codegen_timing_pentium = {0};
codegen_timing_t codegen_timing_686 = {0};
codegen_timing_t codegen_timing_486 = {0};
codegen_timing_t codegen_timing_winchip = {0};
codegen_timing_t codegen_timing_winchip2 = {0};
codegen_timing_t codegen_timing_cyrixiii = {0};
codegen_timing_t codegen_timing_k6 = {0};
codegen_timing_t codegen_timing_p6 = {0};
void codegen_timing_set(codegen_timing_t *timing) { (void)timing; }
int pci_burst_time = 0;
int pci_nonburst_time = 0;

/* ---- 无关机型（Toshiba T3100e / Xi8088）在 keyboard_at.c 中的回调桩 ---- */
int t3100e_notify_set(int value) { (void)value; return 0; }
int t3100e_mono_get(void) { return 0; }
int t3100e_mono_set(int value) { (void)value; return 0; }
int t3100e_config_get(void) { return 0; }
int t3100e_turbo_set(int value) { (void)value; return 0; }
int t3100e_display_set(int value) { (void)value; return 0; }
int xi8088_turbo_get(void) { return 0; }
int xi8088_turbo_set(int value) { (void)value; return 0; }
int chdir(const char *path) { (void)path; return 0; }
