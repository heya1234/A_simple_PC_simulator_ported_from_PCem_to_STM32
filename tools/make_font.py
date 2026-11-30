#!/usr/bin/env python3
"""从 mda.rom 提取 CGA 8x8 字模，生成 src/emu/pcem_font_data.c

PCem V17 的 rom/mda.rom 偏移 0x1800 起是 256 字符 x 8 行的 CGA 字模（2048 字节）。
字模属于 ROM 数据，不随本仓库分发；构建前请自行准备 rom/mda.rom。

用法（在工程根目录或任意位置）：
    python tools/make_font.py [mda_rom 路径]
默认输入：<工程根>/rom/mda.rom
默认输出：<工程根>/src/emu/pcem_font_data.c
"""
import io
import os
import sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
rom_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, 'rom', 'mda.rom')
out_path = os.path.join(root, 'src', 'emu', 'pcem_font_data.c')

if not os.path.exists(rom_path):
    sys.exit('找不到字模 ROM: %s\n（请把 PCem V17 ROM 包中的 mda.rom 放到 rom/ 下）' % rom_path)

data = open(rom_path, 'rb').read()
if len(data) < 0x1800 + 2048:
    sys.exit('mda.rom 太小，偏移 0x1800 处没有 2048 字节字模')

font = data[0x1800:0x1800 + 2048]
lines = []
for i in range(0, len(font), 16):
    lines.append('    ' + ', '.join('0x%02x' % b for b in font[i:i + 16]) + ',')

text = '''/* PCem-M4: CGA 8x8 字模（由 tools/make_font.py 从 rom/mda.rom 生成）
 *
 * 本文件由生成脚本产生，不随源码仓库分发。
 */
const unsigned char pcem4_cga_font[2048] = {
%s
};
''' % '\n'.join(lines)

with io.open(out_path, 'w', encoding='utf-8', newline='\n') as f:
    f.write(text)
print('written %s (%d bytes)' % (out_path, len(font)))
