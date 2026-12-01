# K7 实施记录：会话 B（SPI 写入，逐项授权）

日期：2026-12-01（云端准备完成；设备会话待用户执行）。
授权依据：D-035（用户 2026-12-01 授权 SPI 写入开放）。
参照（硬要求）：`doc/pa220/k7-reference/`（原作者 INSTALLATION/RECOVERY/UPGRADING
逐字入库，GPL-2.0）+ `reports/pa220/P7-2/SPI-IMAGE-ANALYSIS.md`（P7-2A 布局/CRC 证据）。

## 烧写对象（逐项公布——执行前须用户再次确认）

| 项 | 值 |
|---|---|
| 芯片 | Winbond W25Q128BV，16 MiB，SPI bus 0 / CS 0（normal chip） |
| 写入偏移 | **0x250000** |
| 擦写窗口 | **0x170000（0x250000..0x3C0000）**——较原作者 0x14c000 扩大，偏差依据见 D-035 |
| 写入内容 | product BIN，run 46544494831，sha256 `2d1b9bcf6cbd55751c242c86af31952c214be6a8bde7fe14b4f05cc837f7f68a`，**1,506,184 字节（0x16FB88）**（写入前现场重新校验）。【勘误 2026-12-01】原行 `90077270…/1,503,016B` 系 K5 两标签错写（90077270 实为 RAM test BIN 尺寸）；CI annotations 定案见修正 3 |
| 不触碰 | 0x0-0x7ffff（PA stage 1/1.5）、0x100000（原厂 U-Boot，恢复路径）、0xe00000/0xe10000（env 区，由 saveenv 自行管理）、failsafe SPI 芯片 |
| 恢复方案 | 自制 U-Boot 损坏 → PA 原厂 U-Boot 接管（`Kingfisher(ram) (mp)#`，9600）→ 重走第 12 步；原机状态回退 = 步骤 11 的 SPI 全量备份经 U-Boot/Linux 写回 |

## 会话 B 步骤（= 原作者 INSTALLATION.md 第 9-14 步，标注本项目偏差）

> ⚠️ **【2026-12-01 勘误】本节所有长度常量 `0x16EF28`（1,503,016）系 K5
> 记录错标产物（实为 RAM test BIN 尺寸）。product BIN 全长 = `0x16FB88`
> （1,506,184B，sha 2d1b9bcf…）。重烧一律按下方"修正 3 最终版修复方案"
> 执行（`0x16FB88`），勿照抄本节长度；本节保留作为已执行动作的历史记录。**

1. **PC/TFTP 准备**：product BIN + initramfs-kernel.bin（K6 已验证的那个 48MB 文件）
   放 TFTP 目录；PC 静态 IP 192.168.2.10；串口 9600。
2. **进 PA 原厂 U-Boot**：串口 `maint` 进维护菜单 → Reboot 不敲 maint →
   内核加载失败停在 `Kingfisher(ram) (mp)#`（原作者 bootstrap 路径；若设备已是
   K6 后状态、可用 K6 会话方式触发 UBOOT:ABORT 亦可——两种入口等价，以串口
   实际提示为准，先 `printenv` 抄存现场 env）。
3. **RAM 启动本项目 U-Boot**（PA 提示符，9600）：
   `setenv ipaddr 192.168.2.2` / `setenv serverip 192.168.2.10` /
   `setenv ethact octrgmii0` / `tftpboot 0x81000000 u-boot-octeon_pa220.bin`
   （预期 Bytes transferred ≈ 1,503,016）→ `inv_icache` → `go 0x81000000` →
   切 **115200** → `pa-220#`。
4. **RAM 启动 OpenWrt 并全量备份**（`run linux_ram` → root@OpenWrt，密码 password，
   MGT=192.168.2.1；本步骤即"先备份"硬门）：
   - PC：`ssh root@192.168.2.1 "cat /dev/mtd0" > pa220-spi-normal.img`（16MB，秒级）
   - PC：`ssh root@192.168.2.1 "cat /dev/mmcblk0" > pa220-mmcblk0.img`（~29.6GB，15-30 分钟）
   - 双端校验：设备 `sha256sum /dev/mtd0 /dev/mmcblk0` ↔ PC `certutil -hashfile … SHA256`
   - **[证据 B1]** 两个备份文件 + 双端哈希输出
5. **回本项目 U-Boot 并烧写**（reboot → PA U-Boot → 重复第 3 步）：
   - `cpld read d` → **必须 `Reg d = 0x31`**，否则停止（硬门）
   - **[会话 B 修正 1（2026-12-01 实机发现）]** 本项目 tftpboot 经 P6-1C 加固，
     `tftp_get_classify` 只接受 uImage/FIT/FDT/OCTEON 头——裸 flash 二进制被
     "unsupported or malformed file header" 拒绝（原作者文档假定未加固的 2013
     tftpboot）。改用 K4/K6 已验证的 HTTP 上传通道加载（drain-first 设计：
     校验失败不影响字节落位）：`setenv loadaddr 0x21000000` → 浏览器/curl
     POST /upload 上传 product BIN（响应 `{"status":"fail",...}` 为预期，忽略）；
     双保险可再传一份到 0x22000000 后 `cmp.b 0x21000000 0x22000000 1503016`。
   - `sf probe`（预期 W25Q128BV 16MiB）
   - `sf erase 0x250000 0x170000`（**偏差项**：原 0x14c000）
   - `sf write 0x21000000 0x250000 0x16EF28`
     **[会话 B 修正 2（2026-12-01 实机发现）]** 本 2013 U-Boot 的 `sf` 长度参数按
     **十六进制**解析（erase `0x170000` 成功而 write 十进制 `1503016` 被当作
     `0x1503016` → "attempting write past flash size"）。长度一律写
     `0x16EF28`（= 1,503,016）。
   - **[证据 B2]** 以上全部串口输出
6. **读回比对**：`sf read 0x22000000 0x250000 0x16EF28` +
   `cmp.b 0x21000000 0x22000000 0x16EF28` → `Total of N byte(s) were the same`；
   `cmp.b 0x21000000 0x22000000 1503016` → `Total of N byte(s) were the same`；
   不一致 → 重跑 erase/write，**失败期间不得断电**（意外断电也无损：PA U-Boot 仍在）。
   **[证据 B3]**
7. **[会话 B 修正 3（2026-12-01 实机发现；取证修订：Stage2 判据已定界）]** 写入与读回比对成功
   （`cmp.b … 0x16EF28` → Total of 1503016 byte(s) were the same），但重启后
   PA 早期启动段报告 `Found corrupted image at offset 0x250000, continuing
   search` 并回退加载 0x100000 的原厂 U-Boot —— 设备**安全**（PA 链完好、
   恢复网完好；我们的镜像在 0x250000 仅被忽略）。
   **Stage2 扫描判据已从 OEM 备份 stage2 完全反汇编定界**（链接地址 = flash
   偏移 + 0xbfff0000）：扫描函数 VA c002f9a0（flash 0x3f9a0）；helper1 =
   magic+hcrc 门 VA c00082bc（hcrc = zlib crc32，跳过 +0x0c..+0x10，覆盖
   [0,0xc)+[0x10,hlen)，与 update_octeon_header 工具算法一致）；helper2 =
   数据 CRC VA c0008298（crc32(0, buf+hlen, dlen)）；crc32 为 zlib 标准
   （VA c00254e4）。扫描流：4KiB 步进自 0x1000 至 offset ≥ 0x600000——读 0xc0
   头 → magic "BOOT" 且 hcrc ✓（败：静默推进）→ board_type(+0x16)==20021
   （败：静默推进）→ dlen+hlen-0xc0 ≥ 0（败：打印 "Invalid length
   calculated"）→ SPI 读 dlen+hlen-0xc0 字节到 buf+0xc0（败：打印 "Could not
   read %d bytes"）→ crc32(buf+hlen, dlen) == dcrc(+0x1c)？相等 → 打印
   "Found valid …（size=dlen+hlen）" 并记住候选、**继续扫描**（image_type
   +0x2c==1 走记住分支且不打印，stage2 自身头 @0x10000 即此）；不等 →
   **打印 "Found corrupted image …"**。扫描结束加载最后记住的候选引导。
   **无镜像尺寸上界**（仅 6MiB 扫描窗；数据读与引导装载无长度上限）——
   原假设"0x39afff custom 区上界"**被证伪**，该值只是板文件注释约定。
   实机日志顺序（valid@0x100000 size 1310920 → corrupted@0x250000 → boot
   0x100000）与模型完全吻合，且 1310920=0x1400C8=原厂 NOR dlen 0x140008+
   hlen 0xc0 ✓（size 语义吻合）。
   **修订后主假设：K5 product BIN 自身头的数据 CRC 不一致**——flash 字节已
   验证与上传逐字节相同 → CRC 失配只能来自文件本身；corrupted 打印要求
   magic+hcrc/board 全过、仅 dcrc 失败 → 头存在且 hcrc 正确、但数据 CRC 与
   头不匹配（典型成因：头生成后数据区被二次加工未重算）。RAM BIN
   1,506,184 − product 1,503,016 = 0xC60 字节，product 为二次加工产物待核。
   【勘误：此假设后被证伪——两 BIN 头/dcrc 均自洽，0xC60 差值实为 K5 记录
   两标签错写的尺寸差，真因=烧写截断，见下方定案。】
   已离线验证自洽：本地旧构建 P5-2C/P2-3（dcrc ✓）与备份原厂三候选
   0x0/0x10000/0x100000（全 ✓，工具 reports/pa220/K7/octeon-header-decode.py）。
   **所需材料（用户已同意上传仓库）**：① K5 product BIN 原文件【勘误：当时
   误记 1,503,016B/90077270…，实为 1,506,184B/2d1b9bcf…，见下】；② 原作者 PA-220 镜像
   （阳性对照）。收到后：两文件按 Stage2 语义逐门验证 + 头 0xc0 字段 diff +
   尺寸对比。若 product BIN dcrc 断裂 → 修复 = 重算 hcrc+dcrc 后仅重写头
   （无需重建），经用户确认按原程序重烧；若 dcrc 自洽 → 剩余嫌疑为 Stage2
   读缓冲/驱动对超原图像的处理，回退方案 = 瘦身至原厂量级（≤≈1.31MB）。
   **[取证第二轮（2026-12-01，两文件已入库 reports/pa220/K7/evidence/）]**
   ① 用户上传的 `u-boot-octeon_pa220.bin`（1,506,184B，sha256 2d1b9bcf…7f68a；
   dlen=0x16FAC8，五门自洽 ✓）。【勘误 2026-12-01：本块初判"实为 full-build
   RAM test BIN、不是 product BIN"被推翻——见下方"实机定案+标签勘误"：
   K5 记录把两标签写反，2d1b9bcf 即 product BIN 本尊，用户下载与上传无误；
   两个 artifact（`pa220-p5-2c-octeon-{sha}`/`pa220-p9-1-product-{sha}`）
   名字可区分，此前的"文件同名易混淆"担忧针对的是记录标签而非 artifact 名。】
   ② 原作者镜像 `u-boot-octeon_pa220_0.bin`（1,356,136B=0x14B168，dlen=
   0x14B0A8，五门自洽 ✓）——阳性对照成立；且 0x250000+0x14B168=0x39B168
   **越出**板注释窗 0x39afff 达 0x169 字节——再次佐证注释非硬门。
   **主假设升级（近确证；定案确证，称谓按标签勘误修正）**：会话 B 经 HTTP
   上传并烧写的是 product BIN（当时误标为 RAM BIN），而手册步骤把写入长度
   写死 0x16EF28（实为 RAM test 尺寸）→ flash 内为**截断的 product BIN**
   （头完好：magic/hcrc/board 全过；数据区差 0xC60=3,168B，
   Stage2 按 dlen 算 CRC 时多读 3,168B 擦除态 0xFF → dcrc 失配 → 打印
   "Found corrupted image"）。会话 B 全部校验（cmp.b/sf read cmp）都以
   0x16EF28 为长度，**无法发现长度与文件头不匹配**——与实机现象
   完全兼容。离线预计算：截断场景 flash 尾 0xC60B×0xFF 的预期 CRC =
   **0x9ed1ff08**；完整 product BIN 场景 = 0xe97f3919（=头内 dcrc）。
   **实机判别（只读、无需确认）**：
   ```
   sf probe
   sf read 0x22000000 0x250000 0x100
   md.b 0x22000000 0x100          ← 头 +0x18 字节：16 fa c8=product BIN / 16 ee 68=RAM test BIN
   sf read 0x22000000 0x250000 0x16FB88
   crc32 0x220000C0 0x16FAC8      ← 9ed1ff08=截断实锤 / e97f3919=完整 product BIN / 其它=见下
   ```
   （0x16FB88 读至 0x3BFB88，全程在已擦除区 0x250000..0x3C0000 内，安全。）
   **修复方案（中间版，作废勿执行）**：本版曾指示下载 pa220-p9-1-product
   核对 sha 90077270…/1,503,016（0x16EF28）重烧——其依据的 "90077270=
   product" 映射系 K5 记录错标，**整段作废**；正确流程见下方
   "修复方案（最终版）"。此段保留仅为取证完整。
   **防呆加固（入库本手册，B2' 步骤）**：HTTP 上传后、sf write 前必做——
   设备端 `crc32 0x21000000 <文件全长>` 与本地文件 crc32 比对一致才允许
   写 flash（本例若先做此步，0x16EF28 vs 0x16FB88 的身份错配当场暴露）。
   **[实机定案（2026-12-01）+ 标签勘误——修正 3 最终结论]** 用户执行只读判别：
   头 md.b 实测 +0x18=`00 16 fa c8`（dlen=0x16FAC8）、+0x1c=`e9 7f 39 19`、
   +0x00=`10 00 01 3f`；`crc32 0x220000C0 0x16FAC8` 实测 = **`9ed1ff08`** =
   预计算"真数据+0xC60B×0xFF"截断值——**烧写截断实锤，根因闭环**。
   **用户随后下载 artifact `pa220-p9-1-product-{sha}`（run 46544494831）核对
   sha256 = 2d1b9bcf…7f68a——推翻"下载错文件"假设。云端直读 CI annotations
   （check-run 142291514208）+ 核对 477f658a 版工作流（line150 full 步打
   "RAM test BIN" notice、line194 product 步打 "PRODUCT BIN" notice，与现
   HEAD 无差异）定案：两标签在 K5 记录中被写反，权威映射 =**
   **PRODUCT BIN = 2d1b9bcf…7f68a，1,506,184B（0x16FB88），dlen=0x16FAC8**
   **RAM test BIN = 90077270…a8b91，1,503,016B（0x16EF28）**
   （product 大 0xC60 合理：含 ubootenter 倒计时窗；RAM test 无 BOOTDELAY，
   abortboot 路径被链接器丢弃）。**最终根因：手册把 product 写入长度错写成
   0x16EF28（RAM test 尺寸）→ 会话 B 烧写 product BIN 截断 0xC60B → Stage2
   按 dlen 算 CRC 多读 3,168B 擦除态 0xFF → dcrc 失配 → "corrupted"。文件
   身份、下载来源、手册烧写程序（对正确长度而言）全部无误。**
   **修复方案（最终版；✅ 已于 2026-12-01 实机执行成功——修正 3 CLOSED）**：无需任何新下载——evidence/u-boot-octeon_pa220.bin 即
   product BIN 本尊，2d1b9bcf/1,506,184B）：
   参考值：整文件 crc32 = **0d959ba0**（0x16FB88B）；数据区 dcrc = e97f3919
   （=头内 +0x1c）；烧写末址 0x250000+0x16FB88=**0x3BFB88** < 擦除窗末
   0x3C0000 ✓（erase 0x170000 范围不变）。
   1. 加载 product BIN 到 0x21000000（HTTP 上传通道，会话 B 已验证；或
      `tftpboot 0x21000000 <文件名>`，本 BIN 带合法 OCTEON 头，加固 tftp
      放行）。
   2. **B2' 防呆门（强制）**：`crc32 0x21000000 0x16FB88` 必须等于 **0d959ba0**
      ——不符即停（该门同时校验长度与内容身份）。
   3. `cmp.b 0x21000000 0x22000000 0x16FB88` 双 RAM 拷贝一致。
   4. `sf erase 0x250000 0x170000`（破坏性，需确认；范围同会话 B，覆盖新末址
      0x3BFB88；env/OEM bootloader 不触碰，断电无损可重做）。
   5. `sf write 0x22000000 0x250000 0x16FB88`。
   6. `sf read 0x23000000 0x250000 0x16FB88` + `cmp.b 0x22000000 0x23000000
      0x16FB88` → 全同。
   7. （决定性复核）`crc32 0x220000C0 0x16FAC8` → 预期 **e97f3919**（=头内
      dcrc；此值相等即 Stage2 必过——与 9ed1ff08 截断值对照）。
   8. 重启 → 预期 "Found valid … at offset: 0x250000, size: **1506184**
      bytes" → bootdelay 5 → 本项目 U-Boot flash 引导（续 B4-B6 验收）。
   任一门不符 → 停止回报云端，不得写 flash。
   **[执行结果（2026-12-01）：全部 PASS，修正 3 CLOSED]** 用户实际序列：
   `crc32 0x21000000 0x16FB88` → **0d959ba0**（B2' 门 PASS）→
   `sf erase 0x250000 0x170000` OK → `sf write 0x21000000 0x250000 0x16FB88`
   OK（1,506,184B 全长）→ `reset` → 启动日志：
   `Found valid SPI bootloader at offset: 0x250000, size: 1506184 bytes` →
   `Loading bootloader from SPI offset 0x250000` → 本项目 U-Boot 2013.07
   （Build time Dec 01 2026 - 00:23:13，与 run 46544494831 构建时间吻合）
   → CPLD reg d=0x31 → bootdelay 5 → ubootenter 监听 → window closed →
   内核搜索失败（无 OS，K8 处理）→ pa220 web DHCP banner → `pa-220#`。
   良性警告（交接 env CRC / SPI env bad CRC 待首次 saveenv 消除 / PHY
   not found ×8）与观察项记录见
   reports/pa220/K7/evidence/B3B4-flash-boot-success.md。
7. **首次 flash 引导**【✅ 2026-12-01 完成，证据 B4=evidence/B3B4-flash-boot-success.md】：断电重启 → 115200 → 本项目 U-Boot 倒计时（CONFIG_BOOTDELAY=5）
   → `pa-220#`；✅ 版本/构建时间与 product 一致（Dec 01 2026 - 00:23:13）、
   ✅ `pa220 web` 已起（DHCP banner）；⏳ 浏览器访问 `/version` 200（待补）。
8. **saveenv 验证**【✅ 2026-12-01 完成，证据 B5=evidence/B4B6-final-acceptance.md】：`setenv ipaddr/serverip/ethact` → `saveenv` → 断电重启 →
   `printenv` 确认持久化。✅ 实测：`Valid environment: 2`（0xe00000+0xe10000
   双冗余副本），重启后 `*** Warning - bad CRC` 消失、ipaddr/netmask 持久。
9. **flash 启动回归**【✅ 2026-12-01 完成，证据 B6=evidence/B4B6-final-acceptance.md】：从 flash 启动状态下跑 K6 清单核心项（/version、/sysinfo、
   /api/storage、上传+dry-run）确认 flash 形态功能等价。✅ /version（D-034
   schema 逐字段）、✅ /api/storage（7 条目与 P7-3A 一致，同 RAM 形态）；
   上传+dry-run 未随转录提供，K7 完成按用户 2026-12-01 明确宣布
   （"K7 完成。继续推进。"）为验收结论（K8 安装实测将再覆盖上传链路）。
   **——K7 CLOSED（2026-12-01，用户宣布）——**

## 云端待办（本里程碑，已完成）

- [x] 原作者三文档逐字入库 + SHA256SUMS（doc/pa220/k7-reference/）
- [x] D-035 授权与框架决策
- [x] 本执行手册（含逐项公布表与偏差声明）
- [x] 用户执行会话 B → 证据 B1-B6 回填（2026-12-01 全部完成：B1/B2/B3 见
  evidence/B3B4-flash-boot-success.md，B4/B5/B6 见 evidence/B4B6-final-acceptance.md；
  **K7 CLOSED，用户宣布**）
- [ ] Web 备份端点（见下节）作为 K7.5 云端里程碑实现，供 K8 会话 C 使用

## Web 备份功能（用户 2026-12-01 提问，结论与排期）

**结论：可行**，且是 uBootKit 同款能力（参考仓库 backup.c + backup.html：经 SPI/
MMC 读出并导出下载；我们的 D-033 页面契约直接适用）。PA-220 方案：

- `GET /backup.html`（uBootKit 原版页面资产）+ 下载端点：
  - `/api/backup/spi/full`（16MB 全量）、`/api/backup/spi?offset=&size=`
    （4KiB 对齐有界区间，只读）
  - `/api/backup/emmc/part?index=N`（按 /api/storage 实况分区的 start_lba/sectors
    有界导出）
  - eMMC 全盘（28GB）不建议走 HTTP（单连接长时传输风险），沿用原作者 RAM Linux
    方法；或实现带显式确认的分区级下载。
- 工程：新增动态流式响应模式（RAM 环形缓冲 1-2MB，设备读与 TCP 分段协作推进，
  watchdog 喂狗，Content-Length 预置，连接模型不变）+ pa220_backup 只读模块
  （spi/eMMC 读封装 + 边界校验）+ backup.html 资产 + Host 回归。工作量 ≈ K5 量级
  （1-2 个云端会话）。
- **排期**：会话 B 不依赖它（备份走原作者已验证的 RAM Linux 方法）；实现排在
  会话 B 之后、**K8 会话 C（eMMC 安装）之前**（会话 C 的"先只读盘点与备份"硬门
  正好用上），并作为 K8 备选导出通道。

## 边界

- 会话 B 之前云端不再改代码（product BIN 已由 run 46544494831 冻结）。
- 所有写入动作以执行日的**现场逐项公布 + 用户确认**为准（D-035）；
  本手册的偏移/哈希在执行日重新核对。
