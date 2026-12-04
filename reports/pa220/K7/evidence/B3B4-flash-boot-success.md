# [B3 修正/B4 首次 flash 引导] 证据转录（2026-12-01）

用户串口逐字转录（E0 规则：转录即完整日志）。设备：PA-220，从网络加载的
RAM 版 U-Boot（pa-220# 提示符）执行重烧。

## 重烧命令序列（修正 3 最终版修复方案，实际执行）

```
pa-220# setenv loadaddr 0x21000000
pa220 web: RAM-only DHCP server enabled on MGT octrgmii0
Pool: subnet .100-.107, lease 3600s; use a direct cable or isolated VLAN
pa-220# crc32 0x21000000 0x16FB88
crc32 for 21000000 ... 2116fb87 ==> 0d959ba0        ← B2' 身份门 PASS（参考值 0d959ba0）
pa-220# sf erase 0x250000 0x170000
SF: 1507328 bytes @ 0x250000 Erased: OK             ← 破坏性步（已按 D-035 公布+确认）
pa-220# sf write 0x21000000 0x250000 0x16FB88
SF: 1506184 bytes @ 0x250000 Written: OK            ← 全长写入（对照上轮 0x16EF28 截断）
pa-220# reset
```

（未单独执行 sf read 回读 cmp 与步骤 7 数据区 crc32：Stage2 自身的
magic/hcrc/board/CRC 全门校验即更强的端到端读回验证，结果见下。）

## 重启后完整启动日志（修正 3 CLOSED 证据）

```
N0.LMC0 Configuration Completed: 8192 MB

Warning: Board descriptor tuple not found in eeprom, using defaults

KINGFISHER board revision major:1, minor:0, serial #: unknown

OCTEON CN7130-AAP pass 1.2, Core clock: 1000 MHz, IO clock: 500 MHz, DDR clock: 800 MHz (1600 Mhz DDR)

Base DRAM address used by u-boot: 0x20fc00000, size: 0x400000

DRAM: 8 GiB

Clearing DRAM...... done

Using default environment

SF: Detected W25Q128BV with page size 256 Bytes, erase size 4 KiB, total 16 MiB

Found valid SPI bootloader at offset: 0x100000, size: 1310920 bytes

Found valid SPI bootloader at offset: 0x250000, size: 1506184 bytes

Loading bootloader from SPI offset 0x250000, size: 1506184 bytes

Environment passed by remote boot loader has a bad CRC!

U-Boot 2013.07 (Build time: Dec 01 2026 - 00:23:13)

Octeon unique ID: 020000710919f31e0597
Using DRAM size from environment: 8192 MBytes
Board: Palo Alto Networks PA-220 (SDK U-Boot)
PA220 board revision major:1, minor:1, serial #: 012801031163
OCTEON CN7130-AAP pass 1.2, Core clock: 1000 MHz, IO clock: 500 MHz, DDR clock: 800 MHz (1600 Mhz DDR)
Base DRAM address used by u-boot: 0x20f000000, size: 0x1000000
DRAM: 8 GiB
SF: Detected W25Q128BV with page size 256 Bytes, erase size 4 KiB, total 16 MiB
*** Warning - bad CRC, using default environment

CPLD:  version 7, reg 5 = 0x04, reg d = 0x31 (cfg 0x300a0001b04 tim 0x406780014d690100)
Configuring DLM0 for QSGMII/QSGMII
MMC:   Octeon MMC/SD0: 0
Net:   Phy not found
PHY reset timed out for Generic PHY (devad: -1, reg: 0xffff)
Phy not found
PHY reset timed out for Generic PHY (devad: -1, reg: 0xffff)
Phy not found
PHY reset timed out for Generic PHY (devad: -1, reg: 0xffff)
Phy not found
PHY reset timed out for Generic PHY (devad: -1, reg: 0xffff)
Phy not found
PHY reset timed out for Generic PHY (devad: -1, reg: 0xffff)
Phy not found
PHY reset timed out for Generic PHY (devad: -1, reg: 0xffff)
Phy not found
PHY reset timed out for Generic PHY (devad: -1, reg: 0xffff)
octeth0, octeth1, octeth2, octeth3, octeth4, octeth5, octeth6, octeth7, octrgmii0 [PRIME]
Type the command 'usb start' to scan for USB storage devices.

Hit any key to stop autoboot:  5 Node 0 Interface 0 has 4 ports (QSGMII)
Node 0 Interface 1 has 4 ports (QSGMII)
Node 0 Interface 2 has 4 ports (NPI)
Node 0 Interface 3 has 4 ports (LOOP)
Node 0 Interface 4 has 1 ports (AGL)
SGMII0: Port 0 link timeout
SGMII0: Port 1 link timeout
SGMII0: Port 2 link timeout
SGMII0: Port 3 link timeout
SGMII1: Port 0 link timeout
SGMII1: Port 1 link timeout
SGMII1: Port 2 link timeout
SGMII1: Port 3 link timeout
pa220 ubootenter: listening on MGT octrgmii0 UDP 37541 for UBOOT:ABORT
octrgmii0: Down (port 24) (AGL)
 2 octrgmii0: Up 1000 Mbps Full duplex (port 24) (AGL)
 0 
pa220 ubootenter: window closed (no valid request received)
** File not found /vmlinux.oct3-mp **
** File not found /vmlinux.oct3-mp.bak **
## No elf image at address 0x21000000
pa220 web: RAM-only DHCP server enabled on MGT octrgmii0
Pool: subnet .100-.107, lease 3600s; use a direct cable or isolated VLAN
pa-220# 
```

## 判读

| 关卡 | 实测 | 判定 |
|---|---|---|
| B2' 身份门 | crc32 = 0d959ba0（= 本地 product BIN） | PASS |
| Stage2 magic/hcrc/board/dcrc 全门 | Found valid @0x250000 size **1506184** | PASS（对照上轮 corrupted） |
| Stage2 选中并加载 | Loading bootloader from SPI offset 0x250000 | PASS（0x100000 仅记录未选中） |
| 产物溯源 | Build time Dec 01 2026 - 00:23:13 ≈ run 46544494831（created 00:21:12Z） | 烧写物=K5 product 构建确认 |
| CPLD 硬门 | reg d = 0x31 | PASS（normal chip） |
| product 特性（flash 形态） | bootdelay 5 倒计时窗 + ubootenter UDP 37541 监听 → window closed | PASS |
| Web 栈（flash 形态） | pa220 web RAM-only DHCP server banner | PASS |
| 无 OS 兜底 | /vmlinux.oct3-mp not found → 落回 web+提示符 | 按设计（K8 装 OS） |

## 良性警告与后续观察项（均不阻塞）

1. `Environment passed by remote boot loader has a bad CRC!`（Stage2→stage3
   交接 env）：待与 OEM 引导日志（修正 3 取证轮的 PA U-Boot 启动段）对比，
   若 OEM U-Boot 同打此行则为 OEM 正常态；DRAM size 仍经 env 正确传递
   （Using DRAM size from environment: 8192 MBytes）。非阻塞。
2. `*** Warning - bad CRC, using default environment`：SPI env @0xe00000 为
   OEM 格式，本项目 U-Boot 首次 `saveenv` 后即消除——B5 验收动作顺带覆盖。
3. `Phy not found` ×8（QSGMII 口空载）+ SGMII link timeout ×8：与 RAM 会话
   行为一致，MGT octrgmii0 正常 Up 1000Mbps（AGL 口）。非阻塞。
4. 内核搜索失败（/vmlinux.oct3-mp）：设备未装 OS，K8 eMMC 安装里程碑处理。

## 状态

- 会话 B 修正 3：**CLOSED**（根因=手册长度常量错标 0x16EF28→截断烧写；
  修复=全长 0x16FB88 重烧；证据=本文件）。
- B4：**部分完成**——版本/构建时间 ✓、`pa220 web` 起 ✓；待浏览器
  `/version` 200 确认。
- 待办：B5（saveenv 持久化）、B6（flash 形态 K6 核心项回归）。
