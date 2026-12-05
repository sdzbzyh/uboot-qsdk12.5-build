# OpenWrt 只装到 p3（保留出厂分区表）

脚本：`scripts/pa220-install-p3`（在 initramfs 里运行）。CI：`.github/workflows/pa220-kernel-p3-inspect.yml`（推送脚本时自动运行）。

## 为什么不能用原版 pa220-install
- 原版会重写整张分区表，内核放到 p1（ext3），根文件系统放到 p2。
- 发布版内核的命令行写死在 ELF 的 `CMDLINE:` 区（patch-cmdline，位于 .text），内容是 `-root=/dev/mmcblk0p2 …`。开头的 `-` 表示忽略 U-Boot 传的参数，所以内核只会挂载 p2（出厂布局下 p2 是 PAN-OS sysroot0）。
- 出厂布局的 p1 是 PAN-OS maint（1.9 MiB），放不下 13 MB 的内核。

## 做法
- 内核原位改一个字节：`mmcblk0p2` → `mmcblk0p3`。v1.0.2-beta 的偏移是 5155，改前改后的 sha256 见 `K10/kernel-p3/v1.0.2-beta/patch.env`。CI 用 busybox 跑过自检：`selftest.txt`。
- p3 格式化为 ext4，并关掉 `64bit`、`metadata_csum`、`orphan_file`。原因：这个 U-Boot 的 ext4 读取代码按 32 字节组描述符读（`sizeof(struct ext2_block_group)`），不支持 64bit。内核放在 `p3:/boot/vmlinux.oct3-mp`。
- 首次启动前做的修正：
  - 删除 `etc/uci-defaults/99-pa220-boot-mount`，否则它会把 p1（PAN-OS maint）挂到 /boot。
  - 把 `lib/upgrade/platform.sh` 的 `PA220_BOOTDEV` 和 `PA220_ROOTDEV` 指向一个不存在的设备。这样即使 `sysupgrade -F` 也会在第一次 mount 时失败，不会写 p1 或格式化 p2。
- 检查项：板名、必须从 ramfs 运行、eMMC 没有分区被挂载、p3 的起点和大小必须等于出厂值（8004032 / 8000064）、内核 sha256 必须在已知列表里（或用 `PA220_KERNEL_OFFSET` 指定偏移，并校验该位置前 19 字节）、改后 sha256、写入后读回 sha256。
- U-Boot：`ext4load mmc 0:3 0x21000000 /boot/vmlinux.oct3-mp && bootoctlinux 0x21000000 numcores=4 endbootargs`。先手动启动确认能起来，再保存为 bootcmd。

## 状态
- 2026-12-05 用户实机确认：v1.0.2-beta 按本脚本装到 p3 后能启动（ext4 去掉 `64bit`，内核 `/boot/vmlinux.oct3-mp`）。
- v34 起 U-Boot 自带启动管理页（`/boot.html`）和 `pa220boot mmc 0:N` 命令：未修补 `root=` 的官方内核也能从 p3 启动（只在内存里改 `CMDLINE:` 的分区号，文件不动），见 `doc/PA220.md`“启动管理”。
- 下一阶段是定制 OpenWrt：p3 布局的 sysupgrade、CMDLINE 改为 p3、/boot 挂载。
