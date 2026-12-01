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
| 写入内容 | product BIN，run 46544494831，sha256 `9007727022e6c4b214f3661173964ec2c77c88e3f9490ef3df5b263c709a8b91`，1,503,016 字节（写入前现场重新校验） |
| 不触碰 | 0x0-0x7ffff（PA stage 1/1.5）、0x100000（原厂 U-Boot，恢复路径）、0xe00000/0xe10000（env 区，由 saveenv 自行管理）、failsafe SPI 芯片 |
| 恢复方案 | 自制 U-Boot 损坏 → PA 原厂 U-Boot 接管（`Kingfisher(ram) (mp)#`，9600）→ 重走第 12 步；原机状态回退 = 步骤 11 的 SPI 全量备份经 U-Boot/Linux 写回 |

## 会话 B 步骤（= 原作者 INSTALLATION.md 第 9-14 步，标注本项目偏差）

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
7. **[会话 B 修正 3（2026-12-01 实机发现，进行中）]** 写入与读回比对成功
   （`cmp.b … 0x16EF28` → Total of 1503016 byte(s) were the same），但重启后
   PA 早期启动段报告 `Found corrupted image at offset 0x250000, continuing
   search` 并回退加载 0x100000 的原厂 U-Boot —— 设备**安全**（PA 链完好、
   恢复网完好；我们的镜像在 0x250000 仅被忽略）。判据来自 PA 专有 stage1/1.5
   （不在开源树）。**主假设：尺寸上界** —— 板头注释 custom 区
   0x250000..0x39afff（≈0x14B000），原作者镜像 ≈1.3MB 恰在其中；本项目
   product BIN 0x16EF28=1,503,016B 越界 ≈0x24F28。取证：① `md.b 0x21000000 0x100`
   转储镜像头由云端解码；② 用户用提取脚本从 pa220-spi-normal.img 抽取 stage1
   中 "Found corrupted image at offset" 字符串周边代码，云端定界常量。
   候选修复：A) 构建 ≤0x14B000 的瘦身 product BIN（需评估 D-033 资产约束下的
   裁剪空间）；B) 若上界实为更大常量则按实定界。修复方向经用户确认后执行。
7. **首次 flash 启动**（待修正 3 解决后）：断电重启 → 115200 → 本项目 U-Boot 倒计时（CONFIG_BOOTDELAY=5）
   → `pa-220#`；验收：版本/构建时间与 product 一致、`pa220 web` 可起、
   浏览器访问 `/version` 200。**[证据 B4]**
8. **saveenv 验证**：`setenv ipaddr/serverip/ethact` → `saveenv` → 断电重启 →
   `printenv` 确认持久化。**[证据 B5]**
9. **flash 启动回归**：从 flash 启动状态下跑 K6 清单核心项（/version、/sysinfo、
   /api/storage、上传+dry-run）确认 flash 形态功能等价。**[证据 B6]**

## 云端待办（本里程碑，已完成）

- [x] 原作者三文档逐字入库 + SHA256SUMS（doc/pa220/k7-reference/）
- [x] D-035 授权与框架决策
- [x] 本执行手册（含逐项公布表与偏差声明）
- [ ] 用户执行会话 B → 证据 B1-B6 回填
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
