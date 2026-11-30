#!/usr/bin/env python3
"""向 PCem-M4 串口发送按键（调试/备用输入工具）。

用法：
    python tools/send_key.py f1        # 发送 F1（先 xterm 编码再 VT100 编码，两者都发）
    python tools/send_key.py del
    python tools/send_key.py enter
    python tools/send_key.py esc
    python tools/send_key.py up
    python tools/send_key.py down
    python tools/send_key.py raw 1b 5b 31 31 7e
    python tools/send_key.py text "dir"      # 发送字符 + 回车
    python tools/send_key.py debug           # 切换键盘回显（#k）

串口默认 COM6 115200；可用第二个参数指定。
"""
import sys
import time

try:
    import serial
except ImportError:
    sys.exit("需要 pyserial: pip install pyserial")

KEYS = {
    'f1':  [[0x1b, 0x5b, 0x31, 0x31, 0x7e], [0x1b, 0x4f, 0x50]],
    'f2':  [[0x1b, 0x5b, 0x31, 0x32, 0x7e], [0x1b, 0x4f, 0x51]],
    'f3':  [[0x1b, 0x5b, 0x31, 0x33, 0x7e], [0x1b, 0x4f, 0x52]],
    'f4':  [[0x1b, 0x5b, 0x31, 0x34, 0x7e], [0x1b, 0x4f, 0x53]],
    'f5':  [[0x1b, 0x5b, 0x31, 0x35, 0x7e]],
    'f10': [[0x1b, 0x5b, 0x32, 0x31, 0x7e]],
    'del': [[0x1b, 0x5b, 0x33, 0x7e]],
    'insert': [[0x1b, 0x5b, 0x32, 0x7e]],
    'home': [[0x1b, 0x5b, 0x31, 0x7e], [0x1b, 0x5b, 0x48]],
    'end':  [[0x1b, 0x5b, 0x34, 0x7e], [0x1b, 0x5b, 0x46]],
    'pgup': [[0x1b, 0x5b, 0x35, 0x7e]],
    'pgdn': [[0x1b, 0x5b, 0x36, 0x7e]],
    'up':   [[0x1b, 0x5b, 0x41]],
    'down': [[0x1b, 0x5b, 0x42]],
    'right':[[0x1b, 0x5b, 0x43]],
    'left': [[0x1b, 0x5b, 0x44]],
    'enter':[[0x0d]],
    'esc':  [[0x1b]],
    'tab':  [[0x09]],
    'backspace': [[0x7f]],
    'space':[[0x20]],
}

if len(sys.argv) < 2:
    sys.exit(__doc__)

what = sys.argv[1].lower()
port = 'COM6'
seqs = []

if what == 'text':
    if len(sys.argv) < 3:
        sys.exit("用法: send_key.py text \"...\"")
    text = sys.argv[2]
    seqs = [[ord(ch) for ch in text] + [0x0d]]
    if len(sys.argv) > 3:
        port = sys.argv[3]
elif what == 'raw':
    seqs = [[int(x, 16) for x in sys.argv[2:]]]
    if len(sys.argv) > 2 + len(seqs[0]):
        port = sys.argv[-1]
elif what == 'debug':
    seqs = [[0x23, 0x6b]]          # "#k"
    if len(sys.argv) > 2:
        port = sys.argv[2]
elif what in KEYS:
    seqs = KEYS[what]
    if len(sys.argv) > 2:
        port = sys.argv[2]
else:
    sys.exit("未知按键: %s" % what)

s = serial.Serial(port, 115200, timeout=0.5, write_timeout=2)
for seq in seqs:
    for b in seq:
        s.write(bytes([b]))
        time.sleep(0.008)
    time.sleep(0.05)
s.flush()
s.close()
print("sent to %s: %s" % (port, [['%02x' % b for b in seq] for seq in seqs]))
