# K8 — eMMC 安装实测（会话 C）作战手册

状态：**K8 OPEN**（K7.5 已 CLOSED，见 reports/pa220/K7.5/IMPLEMENTATION.md §11）。
设备当前固件：K7.5 v3 product BIN（sha256 d7b1244f…，1,521,192B = 0x173628），
确认引导成功、/sysinfo 存储与分区卡正常、机壳配色认可、侧边栏含
Flash Backup / U-Boot Update / Reboot 三入口（2026-12-02 用户实测）。

本手册覆盖：会话 C 第 0 步（备份导出与比对 = A 线终端验收）、重启问题取证
（后置修复）、eMMC 安装实测主流程（逐项授权）。所有破坏性操作按
DECISIONS.md:274 逐项公布并经用户确认后才执行。

## 0. 会话 C 第 0 步 — SPI 全量导出与基线比对（只读，非破坏）

**目的**：① A 线（/backup 导出）设备侧终端验收；② 建立 v3 固件态的 SPI
快照存档（D-035"备份先于任何写入"硬门在 K8 开工前的落点）。

1. 浏览器 `/backup.html` → 目标分类 raw → `raw:spi` → full → 下载
   （文件名 `raw_spi_00000000_01000000.bin`，16 MiB，耗时数十秒）。
2. PC 侧比对（基线 = K7 拉取的 OEM 全量 dump，用户侧留存）：

```bash
python3 - <<'EOF'
old = open("k7-oem-spi-dump.bin", "rb").read()          # K7 基线 16MiB
new = open("raw_spi_00000000_01000000.bin", "rb").read() # 本次导出
rows = [("stage1",    0x000000, 0x001d80),
        ("stage1.5",  0x001d80, 0x00e280),
        ("stage2",    0x010000, 0x05f428),
        ("uboot-oem", 0x100000, 0x1400c8),
        ("env",       0xe00000, 0x002000)]
for name, off, ln in rows:
    print(name, "SAME" if old[off:off+ln] == new[off:off+ln] else "DIFF")
v3 = open("u-boot-octeon_pa220.bin", "rb").read()        # v3 CI 产物 1,521,192B
assert len(v3) == 0x173628
print("custom+ext", "SAME" if new[0x250000:0x250000+len(v3)] == v3 else "DIFF")
EOF
```

**通过判据**：五个保留区全部 SAME；custom+扩窗切片与 v3 产物逐字节 SAME。
任何 DIFF → 停，先分析（不得进入写入步骤）。
比对通过后把导出文件与基线一并归档（evidence/），作 K8 的回滚基准。

附：`smem:stage1/stage1.5/stage2/uboot-oem/custom/env` 六个分区导出各点一次，
顺带验收分区目标导出（文件名含基址/长度十六进制）。

## 1. 重启问题取证（后置修复，随会话 C 顺带）

现象：POST /reboot 返回 200 JSON（页面正常），设备不复位。
服务端已证实（host 测试 UBOOT 60/0）：响应先发、全部字节 ACK 后 FIN，
`tcp_core_close` 成功即调 `do_reset`。设备端 `do_reset`
（arch/mips/cpu/octeon/cpu.c）= 清 boot bus lookup + 写
`CVMX_RST_SOFT_RST`（CN7130 走 Octeon3 分支）。

会话 C 取证（点击侧边栏 Reboot 时盯串口）：
- a) 串口打印 `*** reset failed ***` → 软复位写被吞。候选修复：改走
  watchdog 过期复位（octwd，CONFIG_HW_WATCHDOG 在板上"仅在 watchdog_enable
  时运行"——先 `watchdog_enable` 再等超时）或经 CPLD 复位寄存器。
- b) 串口无任何输出、设备不复位 → 触发条件未满足。候选：设备侧 FIN 路径
  与 host 差异（重传/窗口）。修复 = 在 do_reset 前加 syslog 事件插桩定位。
- c) 串口卡死/设备失联 → `hw_watchdog_disable()`（octwd）阻塞。修复 =
  跳过 disable 或改异步。

取证结果回填本节后实施修复，进下一构建回归。

## 2. eMMC 安装实测主流程（逐项授权）

材料：artifacts/pa220/os-images/
- `openwrt-octeon-generic-pan_pa-220-initramfs-kernel.bin` 48,394,104B
  sha256 a09054ed…（K6 同源镜像）
- `openwrt-octeon-generic-pan_pa-220-targz-sysupgrade.tar` 25,631,408B
  sha256 6cc61fa5…

流程（每一步开始前向用户公布对象/范围/备份/恢复并等确认）：

1. **initramfs 上传**（非破坏，RAM-only）：/firmware.html 上传 48MB ELF →
   成功 JSON（size/type=elf）。上传走 RAM 暂存（loadaddr 0x20000000 +
   TOP_MARGIN，1GiB DRAM 内校验已过）。
2. **POST /result 计划**（非破坏）：eMMC 安装计划（existing 模式，默认
   target 分区 2 = start_lba 3968）。核对 JSON 的 target_start_lba /
   required_sectors 与 fab 布局一致后才进入写入授权。
3. **实际写入 eMMC**【破坏，逐项授权】：当前 /result 只出计划不写盘
   （K5 设计）。写入执行器（K8 新增）按计划 chunk 化写 eMMC + 回读 CRC，
   每块授权一次。**前置硬门**：第 0 步比对必须全 SAME + eMMC 原始分区
   表备份导出（/backup `mmc:part*`）完成。
4. **initramfs 引导验证**：写入后 bootm 引导 initramfs（内存 OS，不动
   flash），确认 OpenWRT 起网。
5. **sysupgrade**：initramfs 内通过 sysupgrade.tar 完成持久化安装
   （该步骤走 OpenWRT 自己的写路径，不在 U-Boot 侧授权范围）。
6. **回归验收**：断电重启 → U-Boot v3 → bootcmd 引导 eMMC 分区 2 的
   OpenWRT；/sysinfo 与升级/备份页面在 OpenWRT 接管后不再可达（正常）。

## 3. K8 关闭判据

- [ ] 第 0 步比对全 SAME（A 线终端验收 + 回滚基准归档）
- [ ] 重启问题根因定案（a/b/c 之一）并修复入构建
- [ ] initramfs 上传 + 计划核对（非破坏步骤）
- [ ] eMMC 写入执行器交付（逐块授权 + 回读校验）并通过 host 回归
- [ ] 设备 eMMC 安装实测成功、断电重启进 OpenWRT
- [ ] 回归矩阵全绿 + CI 绿
- 完成后进 K9（发布报告）。
