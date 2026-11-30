#!/usr/bin/env python3
"""生成 src/emu/pcem_386.c 与 src/emu/pcem_386_dynarec.c。

这两个文件是 PCem V17 的 386.c / 386_dynarec.c 的副本，唯一改动：
fetch_ea 的 TLB 快路径（readlookup2/writelookup2 下标）加上虚拟地址范围检查
（本移植的 TLB 只覆盖 0x000000..0x10FFFF，原版直接下标会越界）。

脚本默认从 third_party/pcem/src 读取、写到 src/emu/。
"""
import io
import os
import re

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src_dir = os.path.join(root, 'third_party', 'pcem', 'src')
out_dir = os.path.join(root, 'src', 'emu')

for name, outname in (('386.c', 'pcem_386.c'), ('386_dynarec.c', 'pcem_386_dynarec.c')):
    text = io.open(os.path.join(src_dir, name), encoding='latin-1').read()

    def repl(m):
        indent, member, addr = m.group(1), m.group(2), m.group(3)
        return ('%sif (%s < 0x110000u && %s[%s >> 12] != (uintptr_t)-1)\n'
                % (indent, addr, member, addr))

    text2 = re.sub(r'(\s*)if \(\s*(readlookup2|writelookup2)\[(\w+) >> 12\] != -1\)',
                   repl, text)
    io.open(os.path.join(out_dir, outname), 'w', encoding='latin-1', newline='\n').write(text2)
    print('written %s (patched %d sites)'
          % (outname, len(re.findall(r'0x110000u &&', text2))))
