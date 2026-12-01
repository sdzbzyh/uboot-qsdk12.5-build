# OS 镜像（PA-220 OpenWrt 目标，K8 会话 C 安装材料）

来源：用户提供（2026-12-01），原作者编译的 OpenWrt `pan_pa-220` 目标产物；
原上传位置 reports/pa220/K7/evidence/（K7.5 扩容时移至本目录）。

| 文件 | 身份 | 大小 | sha256（见 SHA256SUMS） |
|---|---|---|---|
| `openwrt-octeon-generic-pan_pa-220-initramfs-kernel.bin` | RAM 引导内核（ELF64，48,394,104B）——**与 K6 上传识别测试所用为同一镜像**（48,394,104B 吻合） | 48,394,104 | a09054ed…0932a |
| `openwrt-octeon-generic-pan_pa-220-initramfs-kernel.zip` | 上项的 zip 原包 | 17,266,276 | acb92575…da2d3 |
| `openwrt-octeon-generic-pan_pa-220-targz-sysupgrade.tar` | OpenWrt sysupgrade 包（kernel 13,123,448B + root 12,494,106B + CONTROL），2026-10-17 构建 | 25,631,408 | 6cc61fa5…1176 |

用途（K8 会话 C）：
1. initramfs-kernel.bin —— 经本项目 U-Boot Web 上传 → RAM 引导 Linux（原作者
   INSTALLATION.md 第 15-16 步路径），或安装前的实测通道。
2. sysupgrade.tar —— 安装对（kernel/root 写入 eMMC 分区，按 P7-3B install
   plan 的 target 选择；kernel≈13MB 需核对目标分区容量——分区 2 3968/8000064
   sectors 等）。
3. 大文件传输路径：eMMC 写入用 U-Boot 内 `mmc write`（RAM Linux ssh cat /
   TFTP），28GB 级不走 HTTP（D-035）；13-48MB 级走 RAM 上传可行。

注意：这批镜像不含 U-Boot——U-Boot 升级走本项目 K7.5-B 页面流程（OCTEON
头 BIN，1,506,184B 版已在 reports/pa220/K7/evidence/）。
