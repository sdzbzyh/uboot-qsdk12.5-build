# K7 参考文档（原作者原文，GPL-2.0 逐字保留）

来源：`sdzbzyh/pa220-openwrt@801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8` 的 `docs/` 目录
（原始作者针对本机型（PA-220 / Kingfisher）的安装、升级与恢复文档）。
2026-12-01 经 GitHub contents API 逐字取回；字节级 SHA-256 见 `SHA256SUMS`。

| 文件 | 内容与用途 |
|---|---|
| `INSTALLATION.md` | 全流程：进入 PA 原厂 U-Boot（`Kingfisher(ram) (mp)#`）→ RAM 启动我们的 U-Boot → RAM Linux 全量备份（SPI 16MB / eMMC 29.6GB，ssh cat + 双端 SHA-256）→ **SPI 烧写程序（第 12 步：cpld read d 门 + sf erase/write 0x250000 + 读回比对）** → 首次 flash 启动与 saveenv |
| `RECOVERY.md` | 恢复网：OpenWrt 坏 → 我们的 U-Boot `run linux_ram` + `pa220-install`；**我们的 U-Boot 坏 → Palo Alto 原厂 U-Boot 仍接管启动**（9600 波特，Kingfisher 提示符）→ 重走第 12 步 |
| `UPGRADING.md` | OpenWrt 后续升级路径（LuCI/sysupgrade，与 U-Boot 烧写无关） |

## 对 K7 的关键结论（详见 reports/pa220/K7/IMPLEMENTATION.md）

1. 烧写目标区 = **0x250000（custom U-Boot 区）**，不动 PA 原厂 stage（0x0-0x7ffff）
   与原厂 U-Boot（0x100000）——即**恢复路径自始保留**。
2. 写入前置门：`cpld read d` 必须等于 `0x31`（normal chip）；`cpld write` 永不使用；
   failsafe SPI 芯片全程不写。
3. 备份在先：经 RAM Linux `cat /dev/mtd0`（SPI 16MB）与 `cat /dev/mmcblk0`
   （eMMC ~29.6GB），双端 SHA-256 比对后留存——这是"回到 PanOS 的唯一途径"。
4. **与原文档的唯一偏差**：原作者窗口 `0x14c000`（约 1.3MB）小于本项目
   product BIN 1,503,016B；窗口扩至 `0x170000`（0x250000..0x3C0000），
   依据 P7-2A：该范围在原机备份中全为 0xFF（env 区 0xe00000 起不受影响）。
   此偏差已作为逐项公布项，经用户确认后执行。
