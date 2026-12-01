# evidence/ 文件身份（2026-12-01 定案）

| 文件 | 身份 | sha256 | 大小 | 头内 dlen |
|---|---|---|---|---|
| `u-boot-octeon_pa220.bin` | **本项目 K5 PRODUCT BIN**（autoboot 窗口构建，run 46544494831 artifact `pa220-p9-1-product-{sha}` 的 .bin） | `2d1b9bcf6cbd55751c242c86af31952c214be6a8bde7fe14b4f05cc837f7f68a` | 1,506,184 B (0x16FB88) | 0x16FAC8 |
| `u-boot-octeon_pa220_0.bin` | **原作者 PA-220 U-Boot 镜像**（其发布包写入 flash 的镜像；阳性对照） | `90a84db7e16c66a3f6a2e33b04ffd37abd7d3ef9630336e8d991aa9035f04657` | 1,356,136 B (0x14B168) | 0x14B0A8 |

两个文件均通过 Stage2 五门验证（magic / hcrc / board=20021 / len≥0 / dcrc），
验证工具：`reports/pa220/K7/octeon-header-decode.py`。

身份依据（PRODUCT 归属）：run 46544494831 的 CI annotations
（check-run 142291514208）：notice "PA-220 PRODUCT BIN" = sha 2d1b9bcf… bytes
1,506,184（由 product 构建步在 477f658a 版工作流 line194 打印）；
"PA-220 RAM test BIN" = sha 90077270… bytes 1,503,016（full 构建步 line150）。
K5 记录曾把两标签写反，已在 reports/pa220/K5/IMPLEMENTATION.md 勘误。

参考 CRC（重烧 B2' 门用）：
- product BIN 整文件 crc32（`crc32 0x21000000 0x16FB88`）= `0d959ba0`
- product BIN 数据区 crc32（`crc32 0x220000C0 0x16FAC8`，完整烧写后）= `e97f3919`（= 头内 dcrc）
- 会话 B 截断烧写（0x16EF28）实况 = `9ed1ff08`（真数据 + 0xC60B×0xFF，已在设备实测）
