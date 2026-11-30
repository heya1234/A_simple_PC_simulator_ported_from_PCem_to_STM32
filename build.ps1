# PCem-M4 build script (ARM GNU Toolchain)
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1
#   powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Flash
#
# Components:
#   src/                  STM32F429 platform (clock/SDRAM/UART/display/main)
#   src/emu/              PCem adaptation layer (mem/io/model/nvr/video/keyboard)
#   third_party/pcem/src  PCem V17 source subset (CPU interpreter + devices)
#   rom/opt495sx.ami      BIOS ROM (64KB, embedded into flash as .rom_image)
#
# Flashing uses pyOCD + fireDAP (UID 5c4931d761597440); serial console is COM6.

[CmdletBinding()]
param(
    [switch]$Flash,
    [string]$ProbeUid = '5c4931d761597440',
    [string]$Target   = 'stm32f429xi',
    [string]$GccHome  = 'G:\pj\.tools\arm-gnu-toolchain-14.3.rel1-mingw-w64-i686-arm-none-eabi',
    [string]$RomPath  = ''
)

$ErrorActionPreference = 'Continue'

$root    = $PSScriptRoot
$src     = Join-Path $root 'src'
$inc     = Join-Path $root 'include'
$lddir   = Join-Path $root 'ld'
$out     = Join-Path $root 'build'
$cmsis   = Join-Path $root 'third_party\CMSIS'
$pcem    = Join-Path $root 'third_party\pcem\src'
$bin     = Join-Path $GccHome 'bin'
$gcc     = Join-Path $bin 'arm-none-eabi-gcc.exe'
$objcopy = Join-Path $bin 'arm-none-eabi-objcopy.exe'
$size    = Join-Path $bin 'arm-none-eabi-size.exe'
$overrides = Join-Path $root 'src\emu\pcem_overrides'

if (-not (Test-Path -LiteralPath $gcc)) { Write-Host "compiler not found: $gcc"; exit 1 }
New-Item -ItemType Directory -Force -Path $out | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $out 'pcem') | Out-Null

$cflags = @(
    '-mcpu=cortex-m4', '-mthumb', '-mfpu=fpv4-sp-d16', '-mfloat-abi=hard',
    '-std=gnu11', '-O2', '-g3',
    '-ffunction-sections', '-fdata-sections',
    '-fno-strict-aliasing', '-fcommon', '-w',
    '-I', $overrides,
    '-I', $pcem,
    '-I', (Join-Path $src 'emu'),
    '-I', $inc,
    "-I$cmsis\Device\ST\STM32F4xx\Include",
    "-I$cmsis\Include",
    '-DSTM32F429xx'
)
$ldflags = @(
    '-mcpu=cortex-m4', '-mthumb', '-mfpu=fpv4-sp-d16', '-mfloat-abi=hard',
    '-T', (Join-Path $lddir 'stm32f429.ld'),
    '-Wl,--gc-sections', "-Wl,-Map=$out\pcem-m4.map"
)
$libs = @('-Wl,--start-group', '-lc', '-lm', '-lgcc', '-Wl,--end-group')

# ---- CGA font data (generated from rom/mda.rom, not distributed) ----
$fontSrc = Join-Path $src 'emu\pcem_font_data.c'
$fontRom = Join-Path $root 'rom\mda.rom'
if (-not (Test-Path -LiteralPath $fontSrc)) {
    if (Test-Path -LiteralPath $fontRom) {
        Write-Host '[FONT] generating src/emu/pcem_font_data.c from rom/mda.rom'
        python (Join-Path $root 'tools\make_font.py')
        if ($LASTEXITCODE -ne 0) { Write-Host '[BUILD] font generation failed'; exit 1 }
    } else {
        Write-Host '[BUILD] rom/mda.rom is required (CGA 8x8 font). Put PCem V17 rom/mda.rom into rom/'
        exit 1
    }
}

# ---- embed BIOS ROM ----
if (-not $RomPath) {
    $RomPath = Join-Path $root 'rom\opt495sx.ami'
}
$romObj = $null
if (Test-Path -LiteralPath $RomPath) {
    $romBin = Join-Path $out 'rom_image.bin'
    $romObj = Join-Path $out 'rom_image.o'
    Copy-Item -LiteralPath $RomPath -Destination $romBin -Force
    & $objcopy -I binary -O elf32-littlearm -B arm `
        --rename-section '.data=.rom_image,alloc,load,readonly,data,contents' `
        $romBin $romObj
    if ($LASTEXITCODE -ne 0) { Write-Host '[BUILD] ROM objcopy failed'; exit 1 }
    Write-Host "[ROM] $RomPath -> .rom_image"
} else {
    Write-Host "[ROM] $RomPath not found, skipping BIOS image"
}

# ---- source lists ----
$pcemFiles = @(
    '386_common.c', 'x86seg.c', 'cpu.c', 'cpu_tables.c',
    'x87.c', 'x87_timings.c',
    'timer.c', 'device.c', 'nmi.c', 'rom.c', '808x.c',
    'fdc.c', 'fdd.c', 'disc_sector.c',
    'pic.c', 'pit.c', 'dma.c', 'rtc.c',
    'keyboard.c', 'keyboard_at.c',
    'vid_cga.c',
    'opti495.c'
)

$srcFiles = @()
$srcFiles += Get-ChildItem -LiteralPath $src -Filter '*.c' | Select-Object -ExpandProperty FullName
$emuDir = Join-Path $src 'emu'
if (Test-Path $emuDir) {
    $srcFiles += Get-ChildItem -LiteralPath $emuDir -Filter '*.c' | Select-Object -ExpandProperty FullName
}

$objects = @()
$failed = $false

foreach ($s in $srcFiles) {
    $rel = $s.Substring($root.Length).TrimStart('\')
    $rel = $rel -replace '\\', '_'
    $o = Join-Path $out ($rel -replace '\.c$', '.o')
    Write-Host "[CC] $rel"
    & $gcc @cflags -c $s -o $o 2>&1 | ForEach-Object { Write-Host $_ }
    if ($LASTEXITCODE -ne 0) { $failed = $true; break }
    $objects += $o
}
if ($failed) { Write-Host '[BUILD] platform/adaptation compile failed'; exit 1 }

foreach ($f in $pcemFiles) {
    $s = Join-Path $pcem $f
    $name = $f -replace '/', '_'
    $name = $name -replace '\\', '_'
    $name = $name -replace '\.c$', '.o'
    $o = Join-Path (Join-Path $out 'pcem') $name
    Write-Host "[CC] pcem/$f"
    & $gcc @cflags -c $s -o $o 2>&1 | ForEach-Object { Write-Host $_ }
    if ($LASTEXITCODE -ne 0) { $failed = $true; break }
    $objects += $o
}
if ($failed) { Write-Host '[BUILD] PCem source compile failed'; exit 1 }

$elf = Join-Path $out 'pcem-m4.elf'
$linkObjects = @($objects)
if ($romObj) { $linkObjects += $romObj }
Write-Host '[LD] pcem-m4.elf'
& $gcc @ldflags $linkObjects @libs -o $elf 2>&1 | ForEach-Object { Write-Host $_ }
if ($LASTEXITCODE -ne 0) { Write-Host '[BUILD] link failed'; exit 1 }

$hexFile = Join-Path $out 'pcem-m4.hex'
$binFile = Join-Path $out 'pcem-m4.bin'
& $objcopy -O ihex   $elf $hexFile
& $objcopy -O binary $elf $binFile
if ($LASTEXITCODE -ne 0) { Write-Host '[BUILD] objcopy failed'; exit 1 }

Write-Host ''
& $size $elf

if ($Flash) {
    Write-Host "[FLASH] pyocd load -> $Target / $ProbeUid"
    python -m pyocd load -u $ProbeUid -t $Target -M under-reset -e auto $hexFile
    if ($LASTEXITCODE -ne 0) { Write-Host '[FLASH] flash failed'; exit 1 }
    Write-Host '[FLASH] done'
}
