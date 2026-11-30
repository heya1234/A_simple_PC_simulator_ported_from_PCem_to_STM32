#!/usr/bin/env python3
"""把软盘镜像上传到 PCem-M4（串口原始协议）。

协议：'I' + 4 字节长度(小端) + 数据 + 4 字节 CRC32(小端)

用法：
    python tools/send_image.py [镜像路径] [串口]
默认：G:\\PJ2\\BOOT.IMG  /  COM6

操作顺序：复位开发板 → 立即运行本脚本（板端有 15 秒接收窗口）。
"""
import os
import struct
import sys
import time
import zlib

try:
    import serial
except ImportError:
    sys.exit("需要 pyserial: pip install pyserial")

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, '..', 'BOOT.IMG')
port = sys.argv[2] if len(sys.argv) > 2 else 'COM6'

data = open(path, 'rb').read()
print("image: %s (%d bytes)" % (path, len(data)))
if len(data) > 1474560:
    sys.exit("镜像超过 1.44MB")

s = serial.Serial(port, 115200, timeout=3, write_timeout=10)
s.write(b'I')
time.sleep(0.2)
s.write(struct.pack('<I', len(data)))
s.write(data)
s.write(struct.pack('<I', zlib.crc32(data) & 0xFFFFFFFF))
s.flush()

t0 = time.time()
resp = b''
while time.time() - t0 < 300:
    chunk = s.read(256)
    if chunk:
        resp += chunk
        if b'OK' in resp or b'ERR' in resp:
            break
s.close()
print("response:", resp.decode('latin-1', 'replace').strip())
