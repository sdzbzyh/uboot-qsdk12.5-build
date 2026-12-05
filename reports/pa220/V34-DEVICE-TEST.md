# PA-220 v34 实机测试清单（收尾 D 项）

> **v34b（2026-12-05）**：第一版 v34（`150b9aad…`）的启动管理页扫描会越界写内存（T4 “Failed to fetch”，之后环境变量页空白，`pa220boot` 也受影响），**不要再刷**。下面已经换成修复后的 v34b，测试步骤不变。

- 固件：`artifacts/pa220/builds/latest/u-boot-octeon_pa220.bin`
  - sha256 `64579c7d5add2832ce60869253664d6b2eca7db7abab08b5f27da3f1f5be2bb0`
  - 1,603,080 B（0x187608），crc32 `a1423af7`，SPI 窗口余量 494,072 B
  - CI run 47506607320（构建提交 5679ad0e，发布提交 a1c6e156），stage2 五项头校验全过
  - 页脚 / 启动横幅：`U-Boot 2013.07 (Build time: Dec 05 2026 - 09:57:15)`
- 前提：设备运行 v33，出厂分区表，p3 是能启动的 OpenWrt（ext4）。
- 顺序：先做不破坏数据的 T0–T8，再做会覆盖 p3 的 T9–T10，T11 可选。每项后面写了“回传”，请把对应内容发给我。
- 全程开着串口日志（终端软件记录到文件，115200 8N1），最后把整份日志发我。

PowerShell 里统一先设：
```powershell
$D = "192.168.1.1"; $B = ".bin"; $J = ".json"
```
（Windows PowerShell 里 `curl` 是别名，一律写 `curl.exe`。）

---

## T0 备份（v33 下做，约 1 小时）

1. **记录当前环境**（U-Boot 命令行）：
   ```
   printenv bootcmd bootdelay
   ```
   回传：输出原文。

2. **SPI 整片备份**：备份页 → SPI → 完整备份（16 MiB），或：
   ```powershell
   curl.exe -o "spi-full$B" -F mode=full -F target=raw:spi "http://$D/backup"
   (Get-Item "spi-full$B").Length      # 应为 16777216
   ```

3. **eMMC 0 扇区到 p3 末尾**（MBR + p1 + p2 + p3，8,194,097,152 B）。单次下载上限 4 GiB，分 4 段：
   ```powershell
   curl.exe -o "emmc-a$B" -F mode=range -F target=raw:mmc -F start=0          -F size=2147483648 "http://$D/backup"
   curl.exe -o "emmc-b$B" -F mode=range -F target=raw:mmc -F start=2147483648 -F size=2147483648 "http://$D/backup"
   curl.exe -o "emmc-c$B" -F mode=range -F target=raw:mmc -F start=4294967296 -F size=2147483648 "http://$D/backup"
   curl.exe -o "emmc-d$B" -F mode=range -F target=raw:mmc -F start=6442450944 -F size=1751646208 "http://$D/backup"
   cmd /c copy /b "emmc-a$B"+"emmc-b$B"+"emmc-c$B"+"emmc-d$B" "emmc-p0-p3$B"
   (Get-Item "emmc-p0-p3$B").Length    # 应为 8194097152
   ```
   - 这份镜像是 T10 整盘写回的输入，也是 T9 之后恢复 OpenWrt 的手段。
   - 回传：每段串口的 `[web] backup sent: … bytes in … ms (… KiB/s; storage read … ms)` 行（v33 备份速度数据）。

4. **记下 p2 末尾 448 扇区的 CRC**（B1 对照用，U-Boot 命令行）：
   ```
   mmc read 0x26000000 0x7a2000 0x1c0; crc32 0x26000000 0x38000
   ```
   回传：crc 值（记为 X）。

---

## T1 刷 v34（在 v33 的网页上）

1. 浏览器 Ctrl+F5 → U-Boot 更新页 → 选 BIN → 上传 → 点 **“更新”**（不是“更新并重启”）。
2. 期望：卡片内圆形进度走完 →“更新完成”。串口（v33 格式）有 `[web] uboot written: 1603080 bytes in … ms (erase …, write …, verify …)` 和 `uboot window verified crc=a1423af7`。
3. 命令行核对：
   ```
   sf probe; sf read 0x23000000 0x250000 0x187608; crc32 0x23000000 0x187608
   ```
   必须是 `a1423af7`。不一致就**不要重启**，把输出发我（救砖通道见 HANDOVER §9）。
4. `reset`，在 5 秒倒计时内按键停住。
5. 期望：启动横幅为 `Build time: Dec 05 2026 - 09:57:15`，网页页脚相同。

回传：第 2 步的串口行和用时、第 3 步的 crc。

---

## T2 现有 bootcmd 照常启动

1. `reset`，**不按键**，让它自动启动。
2. 期望：按 T0 记下的 bootcmd 进入 OpenWrt（p3）。
3. 再次 `reboot`，倒计时内按键回到 U-Boot。

回传：成功或失败；失败时附串口。

---

## T3 串口清爽（C 项，贯穿后面所有步骤）

1. 命令行 `printenv pa220_web_log`，期望：未设置（即级别 0）。
2. 在网页上随意切换各页面、刷新系统信息、打开备份页。期望：**串口没有任何输出**。
3. 环境变量页 → 添加 `pa220_web_log` = `2` → 保存。期望串口只出现一行 `[web] env set pa220_web_log=2 saved`。（v34b 还会多出 `SF: Detected …`、`Erasing SPI flash...done`、`Valid environment: N` 几行驱动输出，v34c 起没有；级别 2 时会照样显示。）
4. 打开网页终端，执行 `version`。期望出现 `[web] webterm exec: version` 和 `rc=…` 两行（这是级别 1 的输出）。
5. 环境变量页删除 `pa220_web_log`。期望出现一行 `[web] env unset pa220_web_log= saved`。之后回到级别 0。

回传：后面测试中你觉得仍然“吵”的串口行（直接贴原文）。

---

## T4 启动管理页（A1 / A3）

1. Ctrl+F5 → 侧边栏 **“启动管理”**（在“加载 Initramfs”下面）。
2. 期望：
   - “当前 bootcmd”显示 T0 记下的值。
   - p3：内容为 ext4（卷标是什么就显示什么），内核 `/boot/vmlinux.oct3-mp`，`root=` 列为 `/dev/mmcblk0p3`，没有警告。
   - p1 / p5 / p6 / p8：ext2/ext3，显示“没有 OpenWrt 内核”。
   - p2（sysroot0，ext3）：可能显示内核 `/boot/vmlinux.oct3-mp`，root= 列为“内核未指定”（v34b 实测如此，多半是原厂内核）。v34c 起选中它会出现红字提示“这个内核没有内置 root=…”。**不要保存它**。
   - 没有分区显示“无法读取（ext4 64bit）”，因为 p3 安装时已关掉 64bit。
   - 扫描几秒内完成，串口**没有** `Failed to mount ext2 filesystem...`。
   - 扫描后打开“环境变量”页，内容正常（第一版 v34 这里是空白）。
   - 可选：命令行 `setenv pa220_web_log 1`，再刷新启动管理页，串口应有 `[web] systems scan: 8 partitions in … ms`，把耗时发我；测完 `setenv pa220_web_log`（不 saveenv）。
3. 保存原始数据：
   ```powershell
   curl.exe -s -o "systems$J" "http://$D/api/systems"
   ```

回传：页面截图 + `systems.json` 的内容。

---

## T5 保存启动项（A2）

1. 启动管理页选中 p3，**不勾选**“启动时在内存中把 root= 改为 p3（pa220boot）”。
2. 下方“将保存的 bootcmd”应为：
   ```
   ext4load mmc 0:3 0x21000000 /boot/vmlinux.oct3-mp && bootoctlinux 0x21000000 numcores=4 endbootargs
   ```
3. 点“保存为启动项” → 确认。期望：
   - 页面显示“✓ 已保存并回读”，“当前 bootcmd”随之更新。
   - 串口出现一行 `[web] bootcmd -> ext4load …`。
4. 命令行 `printenv bootcmd`，与第 2 步一致。
5. `reset` 不按键 → 进入 OpenWrt。

回传：成功或失败。

---

## T6 pa220boot（A4）

### T6a 已修补的内核
1. 回到 U-Boot（倒计时内按键），执行：
   ```
   pa220boot mmc 0:3
   ```
2. 期望：
   - `[boot] loaded mmc 0:3 /boot/vmlinux.oct3-mp (13123448 bytes)`
   - **没有** `root=… ->` 行（内核本来就是 p3）
   - 随后进入 OpenWrt

### T6b 未修补的内核（只在内存里改 root=）
1. 在 OpenWrt 里复制一份内核，把 root 改回 p2：
   ```sh
   cp /boot/vmlinux.oct3-mp /boot/test-p2
   dd if=/boot/test-p2 bs=1 skip=5128 count=28 2>/dev/null; echo
   # 应显示 CMDLINE:-root=/dev/mmcblk0p3
   printf 2 | dd of=/boot/test-p2 bs=1 seek=5155 count=1 conv=notrunc
   dd if=/boot/test-p2 bs=1 skip=5128 count=28 2>/dev/null; echo
   # 应显示 CMDLINE:-root=/dev/mmcblk0p2
   md5sum /boot/test-p2; sync; reboot
   ```
   第一次 `dd` 显示的不是 `CMDLINE:-root=/dev/mmcblk0p3` 时，停下，把输出发我。
2. 倒计时内按键，执行：
   ```
   pa220boot mmc 0:3 /boot/test-p2
   ```
3. 期望：
   - `[boot] loaded mmc 0:3 /boot/test-p2 (13123448 bytes)`
   - `[boot] root=/dev/mmcblk0p2 -> /dev/mmcblk0p3 (RAM only)`
   - 进入 OpenWrt，且 p2（PAN-OS）没有被挂载。
4. 在 OpenWrt 里核对：
   ```sh
   cat /proc/cmdline        # 含 root=/dev/mmcblk0p3
   mount | grep mmcblk0     # 根是 mmcblk0p3，没有 p2
   md5sum /boot/test-p2     # 与第 1 步相同（磁盘上的文件没被改）
   ```
5. 启动管理页里 `test-p2` 不会出现（页面只看标准路径），属正常。删除测试文件：`rm /boot/test-p2; sync`。

### T6c 网页保存 pa220boot 形式
1. 启动管理页选中 p3，**勾选** pa220boot 选项。命令应为 `pa220boot mmc 0:3 /boot/vmlinux.oct3-mp`。
2. 保存 → `reset` 不按键。期望：串口 `[boot] loaded …` → 进入 OpenWrt。

回传：T6a / T6b / T6c 的串口 `[boot]` 行和第 4 步的三条输出。

---

## T7 默认 bootcmd 回退到 p3（A5，不保存）

在 U-Boot 命令行执行：
```
env default -f bootcmd
printenv bootcmd
mw.l 0x21000000 0 0x400
run bootcmd
```
- `printenv` 的末尾应是 `; pa220boot mmc 0:3`。
- `mw.l` 用来清掉内存里残留的旧内核，保证测的是回退路径。
- 期望：两次 p1 `ext2load` 都报找不到文件 → `bootoctlinux` 报错返回 → `[boot] loaded mmc 0:3 /boot/vmlinux.oct3-mp …` → 进入 OpenWrt。
- 这里没有 `saveenv`，下次启动仍用 T6c 保存的 bootcmd。

回传：从 `run bootcmd` 到内核开始启动之间的串口。

---

## T8 其余页面（不破坏数据）

1. **安装页保护（A6）**：
   - 固件更新页上传 OpenWrt initramfs（`openwrt-octeon-generic-pan_pa-220-initramfs-kernel`，48,394,104 B）。
   - “安装选项”里目标 p3 应提示已有 ext4 文件系统（显示卷标），并出现一个必须勾选的确认框。
   - **不勾选**：点“更新”应被阻止。
   - 然后直接离开页面，什么都不写。
2. **拒绝 sysupgrade 包**：固件更新页上传 v1.0.2-beta 的 `…-sysupgrade` tar → 勾选确认 → 点“更新”。期望报错，提示“先启动 initramfs，再在里面运行 pa220-install 或 sysupgrade”。期望不写盘：串口没有 `mmc plan armed`。
3. **加载 Initramfs**：上传同一个 initramfs → 显示“启动成功”。串口出现 `[web] initramfs armed: …` 和 `[web] response drained, booting initramfs: bootoctlinux …`。期望进入 OpenWrt initramfs（只在内存里）。之后 `reboot`，倒计时内按键回 U-Boot。
4. **U-Boot“更新并重启”**：U-Boot 更新页再刷一次同一个 BIN，点“更新并重启”。期望：
   - 串口出现 `[web] uboot written: 1603080 bytes in … ms (erase …, write …, verify …), verified crc=a1423af7` 和 `[web] auto_reboot: …`。
   - 页面显示完成后设备自动复位。
5. **环境变量页**：添加和删除已在 T3 做过。另加 `env` 页“重置单项” `bootdelay`，期望变回 5。
6. **网页终端**：执行 `help`，命令列表完整；再执行 `printenv bootcmd`。
7. **MAC 页**：应显示基址 `08:30:6B:E1:BE:00`、数量 255。原样点保存，期望：
   - 串口 `[web] mac set base=08:30:6B:E1:BE:00 count=255 …`
   - 刷新后不变
8. **备份速度（v34）**：
   ```powershell
   curl.exe -o "speed$B" -F mode=range -F target=raw:mmc -F start=0 -F size=268435456 "http://$D/backup"
   ```
   回传：串口 `backup sent` 行。

回传：每一小项通过或失败；失败时附截图和串口。

---

## T9 写入 p3（会覆盖 OpenWrt，T0 第 3 步必须已完成）

验证 B1（擦除不越界）、eMMC 写入用时、v33 的 bootcmd 链、固件页“更新并重启”。

1. 环境变量页添加 `pa220_web_log` = `1`（看擦除行）。
2. 固件更新页上传 initramfs → 目标 p3 → **勾选**文件系统确认 → 勾选设置 bootcmd → 点 **“更新并重启”**。
3. 期望串口：
   ```
   [web] mmc plan armed lba=8004032 sectors=… confirm=APPLY-…
   [web] mmc region erase lba=8004608 sectors=93184
   [web] mmc region erased (… ms)
   [web] mmc written: 48394104 bytes at lba 8004032 in … ms, verified crc=5b58e78e
   [web] bootcmd -> ext2load mmc 0:1 … ; mmc read 0x21000000 0x7a21c0 0x17138 && bootoctlinux 0x21000000 numcores=4 endbootargs mem=0
   [web] auto_reboot: reset follows once the apply response drains
   ```
   **不应出现** `Caution!`。擦除起点必须是 8004608（不是 8003584）。
4. 设备自动复位，按 bootcmd 链：p1 失败 → 从 p3 读原始 ELF → 进入 OpenWrt initramfs。
5. `reboot`，倒计时内按键，核对 p2 末尾：
   ```
   mmc read 0x26000000 0x7a2000 0x1c0; crc32 0x26000000 0x38000
   ```
   必须等于 T0 的 X。
6. 环境变量页删除 `pa220_web_log`。

回传：第 3 步的串口、`mmc written` 的用时、第 5 步的 crc、上传 48 MB 大约用了多少秒（看页面或手表）。

---

## T10 整盘写回恢复 OpenWrt（R 阶段 + 续传）

1. 备份页 →“写回完整 eMMC 镜像” → 选择 `emmc-p0-p3.bin`。
   - 期望：显示文件大小 8,194,097,152 B、镜像中的分区表、分段数 489。
2. 写入长度选 **“整个文件”** → 勾选“我确认整个 eMMC（包括 part2 和分区表）将被覆盖” → 开始写回。
   - 只写到 p3 末尾，p4 及以后不动。
   - p2 写回的是同样的内容。
3. 进行到第 5 段左右点“本段完成后停止”，再次选择同一个文件。期望：显示“续传：已有 k/489 段校验通过”。然后继续写回。
4. 期望：
   - 页面显示“写回完成并全部校验通过（489 段，用时 …）”
   - 串口有 `[web] restore plan armed: 489 segments, …` 和 `[web] restore complete: …, 8 partitions`
5. 启动管理页：p3 应重新显示 OpenWrt 内核（T9 设的 bootcmd 链已经启动不了 ext4 系统了）。选 p3 保存（T5 的形式）→ `reset` → 进入 OpenWrt。确认系统是 T0 时的状态（配置、你装过的东西都在）。

回传：页面截图（完成态）、总用时、串口那两行。想要每段速度的话，写回前设 `pa220_web_log=2`，串口会有每段的 `erase=` / `write+verify=`。

---

## T11（可选）重新分区并还原（P3 R1）

会改 p4 扩展分区里的分区表，并覆盖旧 p5（pancfg）里的 1 个扇区。下面的步骤能完整还原，但只在你愿意测时做。**整个过程不要重启 U-Boot**：还原数据放在内存里。

1. 命令行先把会被改动的 3 个扇区存进内存：
   ```
   mmc read 0x26000000 0 1
   mmc read 0x26000200 0xf43400 1
   mmc read 0x26000400 0x1143800 1
   crc32 0x26000000 0x600
   mmc part
   ```
   记下 crc（记为 Y）和 `mmc part` 输出。
2. 固件更新页上传 initramfs →“重新分区…” → 范围“p3 之后” → 大小填 `1024`，第二个留空 → 预览。
   - 当前表的 p5–p8 应标红。
   - 新表 p5 起点 16005120、1.00 GiB；p6 从 18104320 起到末尾。
   - 预览里如果提到要清除 GPT，就停下，不要继续。
3. 勾选“我已备份” → 写入分区表。期望：
   - 状态行“已写入并校验通过，目标已设为 p5”
   - 串口 `[web] repart: table verified (5 partitions)`
4. **不要点“更新”**。命令行执行 `mmc rescan; mmc part`，应看到新表。
5. 还原：
   ```
   mmc write 0x26000000 0 1
   mmc write 0x26000200 0xf43400 1
   mmc write 0x26000400 0x1143800 1
   mmc read 0x27000000 0 1; mmc read 0x27000200 0xf43400 1; mmc read 0x27000400 0x1143800 1
   crc32 0x27000000 0x600
   mmc rescan; mmc part
   ```
   crc 必须等于 Y，`mmc part` 必须和第 1 步一样。
6. `reset` → 进入 OpenWrt（p3 不受影响）。

回传：第 2 步预览截图、第 3 步状态、第 4 步和第 5 步的 `mmc part` 与 crc。

---

## 回传汇总
| 项 | 内容 |
|---|---|
| T0 | `printenv` 输出；4 段 `backup sent` 行；X |
| T1 | `uboot written` 行；`crc32` 结果；横幅 |
| T2–T7 | 每项通过或失败；`systems.json`；启动管理页截图；`[boot]` 行；`/proc/cmdline` |
| T8 | 每一小项通过或失败；`backup sent`（256 MiB） |
| T9 | 串口 6 行；p2 末尾 crc；上传用时 |
| T10 | 完成态截图；总用时 |
| T11 | 可选 |
| 全部 | 整份串口日志；你觉得还嫌吵的串口行 |
