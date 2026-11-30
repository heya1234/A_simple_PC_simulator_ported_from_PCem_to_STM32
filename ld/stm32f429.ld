/* PCem-M4: 链接脚本
 *
 * STM32F429IGT6: 1MB Flash @0x08000000, 192KB SRAM @0x20000000, 64KB CCM
 * SDRAM 8MB @0xD0000000（FMC bank2）：
 *   0xD0000000 起 512KB  = PCem 大对象（opcode 表、808x 查询表）
 *   0xD0100000 起 1MB    = 模拟 RAM（见 pcem_port.h）
 *   0xD1000000 起        = malloc 堆
 *
 * .sdram_data/.sdram_bss 由 main.c 在 sdram_init() 之后手动初始化
 * （启动时 SDRAM 还不可用，不能放进 Reset_Handler 的 .data 拷贝流程）。
 */
ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 1024K
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 192K
    CCM   (rwx) : ORIGIN = 0x10000000, LENGTH = 64K
    SDRAM (rwx) : ORIGIN = 0xD0000000, LENGTH = 512K
}

_estack = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
    .isr_vector :
    {
        . = ALIGN(4);
        KEEP(*(.isr_vector))
        . = ALIGN(4);
    } > FLASH

    .text :
    {
        . = ALIGN(4);
        *(.text)
        *(.text*)
        *(.glue_7)
        *(.glue_7t)
        *(.eh_frame)
        KEEP (*(.init))
        KEEP (*(.fini))
        . = ALIGN(4);
        _etext = .;
    } > FLASH

    .rodata :
    {
        . = ALIGN(4);
        *(.rodata)
        *(.rodata*)
        . = ALIGN(4);
    } > FLASH

    /* x86 BIOS ROM 镜像（64KB opt495sx.ami） */
    .rom_image :
    {
        . = ALIGN(4);
        _rom_image_start = .;
        KEEP(*(.rom_image))
        . = ALIGN(4);
        _rom_image_end = .;
    } > FLASH

    .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) } > FLASH
    .ARM : {
        __exidx_start = .;
        *(.ARM.exidx*)
        __exidx_end = .;
    } > FLASH

    _sidata = LOADADDR(.data);

    /* ---- SDRAM 大对象（PCem 的 opcode 表与 808x 查询表）----
     * 必须放在 .data/.bss 之前，否则会被 *(.data*) / *(.bss*) 先匹配走。 */
    .sdram_data :
    {
        . = ALIGN(4);
        _ssdram_data = .;
        *pcem_386_dynarec.o(.data*)
        *808x.o(.data*)
        *386_dynarec_ops.o(.data*)
        . = ALIGN(4);
        _esdram_data = .;
    } > SDRAM AT > FLASH
    _sidata_sdram = LOADADDR(.sdram_data);

    .sdram_bss (NOLOAD) :
    {
        . = ALIGN(4);
        _ssdram_bss = .;
        *pcem_386_dynarec.o(.bss*)
        *808x.o(.bss*)
        *386_dynarec_ops.o(.bss*)
        *pcem_stubs.o(.bss*)
        *pcem_mem.o(.bss.romext)
        *pcem_video.o(.bss.fontdatm)
        . = ALIGN(4);
        _esdram_bss = .;
    } > SDRAM

    .data :
    {
        . = ALIGN(4);
        _sdata = .;
        *(.data)
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sbss = .;
        *(.bss)
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM

    . = ALIGN(8);
    end = .;
    _end = .;
}
