# PA-220 v34b 实机测试结果（T0–T7，2026-12-05）

- 固件：v34b，sha256 `64579c7d5add2832ce60869253664d6b2eca7db7abab08b5f27da3f1f5be2bb0`（CI 47506607320），启动横幅 `Build time: Dec 05 2026 - 09:57:15`。
- 证据（本目录，用户上传后移到这里并改成 ASCII 文件名）：
  - `serial-com16-T0-T7.log`：串口全程（T0 在 v33 下，T1 起是 v34b）
  - `powershell-T0.txt`：T0 备份命令和输出
  - `T4-systems.json`：`GET /api/systems` 原始返回
  - `T4-bootmgr.png`：启动管理页截图
- 测试步骤：`reports/pa220/V34-DEVICE-TEST.md`。

## 汇总

| 项 | 结果 | 依据（串口日志行号） |
|---|---|---|
| T0 备份 | **通过**（第一轮 emmc-a 断开，整组重做） | 37–56 |
| T1 刷 v34b | **通过**；清单里的核对命令写错了长度（我的错误，已改） | 71–145 |
| T2 现有 bootcmd 启动 | **通过** | 148–470 |
| T3 串口分级 | **基本通过**；保存环境变量时仍有驱动输出（v34c 已收） | 503–535 |
| T4 启动管理页 | **通过**；扫描 7 个分区用时 136 ms，无 `Failed to mount` | 534，`T4-*.json/png` |
| T5 保存启动项 | **通过** | 536–840 |
| T6 pa220boot a/b/c | **通过** | 870–1797 |
| T7 默认 bootcmd 回退 p3 | **通过** | 1825–2074 |

## 细节

### T0
- SPI 全片 16 MiB，用时 14,763 ms（1109 KiB/s）。
- eMMC p0–p3 分 4 段下载。
  - 第一轮 emmc-a 在 1432 MiB 处被设备 RST：`[web] listener guard: RST sent after 4000ms idle, state=3`（第 38 行）。curl 最后的瞬时速度只有 2874 B/s，说明 RST 之前传输已经停住。所以合并文件只有 7,548,985,588 B。
  - 用户整组重做，合并后 8,194,097,152 B，正确。
- 各段速度在 6.2–12.5 MB/s 之间（设备读 eMMC 每 2 GiB 约 74–77 s，很稳定），说明慢的是电脑端。两轮之间 MGT 链路多次 Down/Up（100M/1000M），还有一次 PHY `Receive error (code 13: nibble error)`，这些都是电脑或网线一侧的情况。
- 断开的原因（推断，未验证）：电脑写盘跟不上时，接收窗口降到 0，设备停发。设备没有零窗口探测，空闲保护 4 s 后就 RST 了。v34c 的处理见 `reports/pa220/K8/IMPLEMENTATION.md` “v34c”。
- p2 尾部 CRC：`mmc read 0x26000000 0x7a2000 0x1c0`，即 LBA 8003584 起 448 个扇区，crc32 = **`aa8e0d21`**。T9/T10 之后要复核这个值。

### T1
- 在 v33 网页上写入：`[web] uboot written: 1603080 bytes in 10820 ms (erase 4549 ms, write 3346 ms, verify 2176 ms)`，`uboot window verified crc=a1423af7`。
- 命令行核对：清单里写的是第一版 v34 的长度 `0x187528`，所以算出 `022d48e1`（第 141 行）。这是**清单的错误**，用户改用 `0x187608` 后得到 `a1423af7`（第 145 行），正确。清单已改正。

### T2
- 自动启动：`13123448 bytes read in 318 ms (39.4 MiB/s)`，进入 OpenWrt，正常。

### T3
- `pa220_web_log` 未设置时（级别 0），各页面浏览不产生 `[web]` 行。
- 在环境变量页设成 2 后，能看到 TCP 细节行和 `webterm exec` 两行；删除变量后回到级别 0。
- 级别 1 下刷新启动管理页：`[web] systems scan: 7 partitions in 136 ms`。
- 不够“清爽”的地方：每次网页保存环境变量，除了 `[web] env set … saved` 这一行，还有驱动输出的 `SF: Detected W25Q128BV …`（两行，每次开机第一次）、`Erasing SPI flash...Writing to SPI flash...done`、`Valid environment: N`。v34c 已把这些收进 `call_func_capture`（级别 2 显示，失败时照常打出）。
- T1 里大量的 `new SYN … supersedes`、`uboot apply off=…` 行是 **v33** 在刷写时打的（那时横幅还是 06:49:11），不是 v34 的问题。

### T4
- 返回 6 个可显示的分区（p1/p2/p3/p5/p6/p8）。p3 `rootfs`，ext4，内核 `/boot/vmlinux.oct3-mp`，root= `/dev/mmcblk0p3`，`patchable:1`。
- **与清单预期不同**：p2 `sysroot0`（ext3）里也有 `/boot/vmlinux.oct3-mp`，但内核没有内置 `CMDLINE:-root=`，页面显示“内核未指定”，而且可以选。按生成的 bootcmd（不传 root=）启动它，多半找不到根文件系统。它很可能是原厂内核（未验证）。v34c 在选中这类内核时会显示红字提示，但仍允许保存。清单 T4 的预期已改正。
- 扫描后环境变量页是否正常没有单独回传（未验证）；不过扫描之后 T5 的保存和回读都正常（第一版 v34 扫描后环境变量页是空白的）。

### T5
- 网页保存 `ext4load mmc 0:3 … && bootoctlinux …`，串口出现 `[web] bootcmd -> …`，`printenv` 一致，重启进入 OpenWrt。

### T6
- a：`pa220boot mmc 0:3` → `[boot] loaded mmc 0:3 /boot/vmlinux.oct3-mp (13123448 bytes)`，内核命令行 `root=/dev/mmcblk0p3`。
- b：在 OpenWrt 里复制出 `/boot/test-p2`，把字节 5155 改成 `2`，md5 为 `c12c7e079d67cc72fc1073b7f5f076e2`。`pa220boot mmc 0:3 /boot/test-p2` → `[boot] root=/dev/mmcblk0p2 -> /dev/mmcblk0p3 (RAM only)`，按 p3 启动。启动后文件 md5 不变（只在内存里改），测完已删除。
- c：网页保存 `pa220boot mmc 0:3 /boot/vmlinux.oct3-mp`，不按键自动启动，正常。

### T7
- `env default -f bootcmd`（未保存）得到默认链。`mw.l 0x21000000 0 0x400; run bootcmd`：p1 找不到两个文件 → `No elf image` → `pa220boot mmc 0:3` → 进入 OpenWrt。

## 待做
- T8–T11 由用户另找时间在 **v34b** 上做（用户 2026-12-05 决定）；v34c 的改动和回传中发现的新问题一起改完后再统一构建。
