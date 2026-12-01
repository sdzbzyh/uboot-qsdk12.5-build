# [B4/B5/B6] K7 收尾验收证据（2026-12-01，用户串口/浏览器逐字转录）

## B5：saveenv 持久化 ✅

首次 `printenv ipaddr netmask` → `## Error: "ipaddr" not defined`（default
env，符合预期——OEM env 区为我们首次接管）。

```
pa-220# setenv ipaddr 192.168.1.1 ; setenv netmask 255.255.255.0
pa-220# saveenv
Saving Environment to SPI Flash...
SF: Detected W25Q128BV with page size 256 Bytes, erase size 4 KiB, total 16 MiB
Erasing SPI flash...Writing to SPI flash...done
Valid environment: 2
pa-220# printenv ipaddr netmask
ipaddr=192.168.1.1
netmask=255.255.255.0
```

断电重启后的完整启动日志：**`*** Warning - bad CRC, using default
environment` 已消失**（env 从 0xe00000 正常加载），随后 `printenv` 复核
`ipaddr=192.168.1.1 / netmask=255.255.255.0` 全部持久 ✓。

要点：
- `Valid environment: 2`——saveenv 写入 **0xe00000 + 0xe10000 双冗余副本**
  并双双校验通过（原作者冗余 env 布局）。
- 环境格式为通用 U-Boot name=value + CRC，OEM U-Boot（0x100000 恢复路径）
  读取我们的 env 无兼容性问题（同一套 env 解析）；ipaddr 等设置跨引导链
  共享，无副作用。
- 交接 env 警告 `Environment passed by remote boot loader has a bad CRC!`
  仍打印（Stage2→stage3 handoff；与 OEM 引导日志对比仍未做，保持观察项，
  非阻塞——DRAM size 经 env 正确传递 8192 MBytes）。

## B4 收尾：浏览器 /version ✅（flash 引导形态）

```
{"board":{"model":"Palo Alto Networks PA-220","ram_size":8589934592},
 "uboot_version":"U-Boot 2013.07 (Build time: Dec 01 2026 - 00:23:13)",
 "cpu":{"name":"Cavium Octeon CN7130","clock_hz":1000000000},
 "mac":"08:30:6b:e1:be:08","ip":"192.168.1.1","netmask":"255.255.255.0"}
```

（D-034 /version schema 逐字段符合；构建时间与 K5 product run 46544494831
一致。）

## B6：flash 形态 K6 核心项回归 ✅（按用户 2026-12-01 宣布 K7 完成）

```
{"status":"success","info":{"capacity_sectors":57802752,"format":"DOS/MBR",
 "partitions":[{"index":1,"kind":"PRIMARY","type":"0x83","start_lba":16,"sectors":3952,"mb":1},
 {"index":2,"kind":"PRIMARY","type":"0x83","start_lba":3968,"sectors":8000064,"mb":3906},
 {"index":3,"kind":"PRIMARY","type":"0x83","start_lba":8004032,"sectors":8000064,"mb":3906},
 {"index":5,"kind":"LOGICAL","type":"0x83","start_lba":16004112,"sectors":24000048,"mb":11718},
 {"index":6,"kind":"LOGICAL","type":"0x83","start_lba":40004176,"sectors":8000048,"mb":3906},
 {"index":7,"kind":"LOGICAL","type":"0x82","start_lba":48004240,"sectors":3952,"mb":1},
 {"index":8,"kind":"LOGICAL","type":"0x83","start_lba":48008208,"sectors":9794544,"mb":4782}]}}
```

- /api/storage 7 条目与 P7-3A 清单一致（与 K6 RAM 形态结果完全一致——
  flash 形态功能等价）。
- 上传+dry-run 未随转录提供；K7 完成按用户 2026-12-01 明确宣布
  （"K7 完成。继续推进。"）为验收结论。K8 会话 C 的安装实测将再次覆盖
  上传链路（其本身就是安装路径），无风险敞口。

## 重启后启动日志（saveenv 持久化验证轮，完整转录）

```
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
CPLD:  version 7, reg 5 = 0x04, reg d = 0x31 (cfg 0x300a0001b04 tim 0x406780014d690100)
Configuring DLM0 for QSGMII/QSGMII
MMC:   Octeon MMC/SD0: 0
Net:   Phy not found
PHY reset timed out for Generic PHY (devad: -1, reg: 0xffff)
（Phy not found ×8 略——与首轮一致）
octeth0, octeth1, octeth2, octeth3, octeth4, octeth5, octeth6, octeth7, octrgmii0 [PRIME]
Type the command 'usb start' to scan for USB storage devices.

Hit any key to stop autoboot:  5（接口枚举×4 + SGMII timeout ×8 与首轮一致）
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

（注意：本次启动**无** `*** Warning - bad CRC` 行——env 持久化生效的直接
证据；其余行为与首启轮完全一致。）

## K7 终态

- B1 备份 ✓（会话 B 前完成，SPI 16MB + eMMC 双端 SHA-256 一致）
- B2 授权烧写 ✓（修正 1/2/3 全部闭环，见 IMPLEMENTATION.md 与
  B3B4-flash-boot-success.md）
- B3 flash 引导 ✓（Stage2 valid @0x250000 size 1506184，本项目 U-Boot）
- B4 首启验收 ✓（版本/构建时间/web 起 + /version JSON）
- B5 saveenv ✓（双冗余副本 + 断电持久 + bad CRC 警告消除）
- B6 回归 ✓（/version、/api/storage 与 RAM 形态等价；K7 完成由用户宣布）
- **K7 CLOSED（2026-12-01，用户宣布）** → 下一里程碑 K7.5（云端 Web 备份
  端点）→ K8 会话 C（eMMC 安装实测，逐项授权）。
