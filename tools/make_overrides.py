#!/usr/bin/env python3
"""生成 src/emu/pcem_overrides/386_common.h。

内容 = PCem V17 的 386_common.h + 修改 readmem*/writemem* 宏：
本移植的 readlookup2/writelookup2 只覆盖 0x000000..0x10FFFF（272 项），
因此宏里先判断地址范围，超出范围走慢路径（readmembl/writemembl 等）。
"""
import io
import os
import re
import sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
orig_path = os.path.join(root, 'third_party', 'pcem', 'src', '386_common.h')
out_dir = os.path.join(root, 'src', 'emu', 'pcem_overrides')
out_path = os.path.join(out_dir, '386_common.h')

with io.open(orig_path, 'r', encoding='latin-1') as f:
    text = f.read()

new_block = r'''#define PCEM4_FAST_ADDR(v) ((uint32_t)(v) < 0x110000u)

#define readmemb(s,a) ((!PCEM4_FAST_ADDR((s)+(a)) || readlookup2[(uint32_t)((s)+(a))>>12]==(uintptr_t)-1)?readmembl((s)+(a)): *(uint8_t *)(readlookup2[(uint32_t)((s)+(a))>>12] + (uint32_t)((s) + (a))) )
#define readmemw(s,a) ((!PCEM4_FAST_ADDR((s)+(a)) || readlookup2[(uint32_t)((s)+(a))>>12]==(uintptr_t)-1 || (((s)+(a)) & 1))?readmemwl((s)+(a)):*(uint16_t *)(readlookup2[(uint32_t)((s)+(a))>>12]+(uint32_t)((s)+(a))))
#define readmeml(s,a) ((!PCEM4_FAST_ADDR((s)+(a)) || readlookup2[(uint32_t)((s)+(a))>>12]==(uintptr_t)-1 || (((s)+(a)) & 3))?readmemll((s)+(a)):*(uint32_t *)(readlookup2[(uint32_t)((s)+(a))>>12]+(uint32_t)((s)+(a))))
#define readmemq(s,a) ((!PCEM4_FAST_ADDR((s)+(a)) || readlookup2[(uint32_t)((s)+(a))>>12]==(uintptr_t)-1 || (((s)+(a)) & 7))?readmemql((s)+(a)):*(uint64_t *)(readlookup2[(uint32_t)((s)+(a))>>12]+(uint32_t)((s)+(a))))

#define writememb(s,a,v) if (!PCEM4_FAST_ADDR((s)+(a)) || writelookup2[(uint32_t)((s)+(a))>>12]==(uintptr_t)-1) writemembl((s)+(a),v); else *(uint8_t *)(writelookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))) = v
#define writememw(s,a,v) if (!PCEM4_FAST_ADDR((s)+(a)) || writelookup2[(uint32_t)((s)+(a))>>12]==(uintptr_t)-1 || (((s)+(a)) & 1)) writememwl((s)+(a),v); else *(uint16_t *)(writelookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))) = v
#define writememl(s,a,v) if (!PCEM4_FAST_ADDR((s)+(a)) || writelookup2[(uint32_t)((s)+(a))>>12]==(uintptr_t)-1 || (((s)+(a)) & 3)) writememll((s)+(a),v); else *(uint32_t *)(writelookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))) = v
#define writememq(s,a,v) if (!PCEM4_FAST_ADDR((s)+(a)) || writelookup2[(uint32_t)((s)+(a))>>12]==(uintptr_t)-1 || (((s)+(a)) & 7)) writememql((s)+(a),v); else *(uint64_t *)(writelookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))) = v
'''

pat = re.compile(r'#define readmemb\(s,a\).*?#define writememq\(s,a,v\)[^\n]*\n', re.S)
new_text, n = pat.subn(new_block, text, count=1)
if n != 1:
    sys.exit('ERROR: macro block not found in 386_common.h')

os.makedirs(out_dir, exist_ok=True)
with io.open(out_path, 'w', encoding='latin-1', newline='\n') as f:
    f.write(new_text)
print('written %s' % out_path)
