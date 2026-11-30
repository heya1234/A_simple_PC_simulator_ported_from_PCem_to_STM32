# ROM 文件目录（不随源码仓库分发）

本项目运行时需要以下 ROM/数据文件，请自行合法获取（例如 PCem V17 自带的 ROM 包）：

| 文件 | 大小 | 用途 |
|---|---|---|
| `opt495sx.ami` | 65536 B | AMI 386DX + OPTi 495SX 主板 BIOS（PCem roms/ami386dx/opt495sx.ami） |
| `mda.rom` | 8192 B | CGA 8x8 字模来源（偏移 0x1800 处 2048 B；PCem roms/mda.rom） |

放置后重新构建即可：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File ..\build.ps1
```

- BIOS 在构建时以 `.rom_image` 段嵌入 MCU Flash；
- `mda.rom` 由 `tools/make_font.py` 提取成 `src/emu/pcem_font_data.c`（构建时自动生成，不进仓库）；
- 软盘镜像（如 MS-DOS 6.22 启动盘）同样不随仓库分发，可用 `tools/send_image.py` 上传到
  SPI Flash 固化。
