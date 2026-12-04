> **历史文档（最后更新 2026-11-30）。** 其中的状态、分支名和“不得 / 必须 / 禁止”只对当时的阶段有效，不是现行规则。现行规则见根目录 AGENTS.md，当前任务见 reports/pa220/K8/ 下最新的 RESUME 接续文档。

# PA-220 资料索引、证据边界与执行分工

更新：2026-11-29。本文件记录用户指定资料的初步盘点与用途，不宣称已逐行审计每个源码、完整反编译所有二进制或验证第三方文章的实机结论。主线和安全边界仍以 [当前要求](CURRENT-REQUIREMENTS.md)、[执行上下文](EXECUTION-CONTEXT.md)及具体阶段报告为准。

## 目标和分工

- 最终目标：对 uBootKit 功能**逐项评估，并实现所有适合 PA-220 的功能**；不仅限于只读 Web、当前 P4-7 或已完成的子阶段。涉及 IPQ 专有硬件的功能应给出可追溯的不适用结论；尚不明确的列为待研究，不因困难而静默跳过。
- 功能可适配性与是否立即启用/实测是两件事：上传、安装、SPI 维护、环境持久化、启动管理等不因为当前阶段受限就从最终目标中消失；它们需要对应的安全设计、独立阶段、验证及必要的明确授权。初期 Web 只读和 P4-7 安全约束持续有效。
- 云端负责源码与资料研究、实现、测试、交叉构建、离线二进制分析、报告与可复现的验证方案。用户负责实际设备连接、实机执行和云端无法直接完成的操作；应给出步骤、预期、停止条件及所需证据，不应把本可在云端完成的普通仓库分析转嫁给用户。

## 1. 集成仓库 main 根目录资料

仓库：[sdzbzyh/uboot-qsdk12.5-build](https://github.com/sdzbzyh/uboot-qsdk12.5-build)。本次只读盘点的 main commit：[`da755efd49df32f3e85d231745212674737feba5`](https://github.com/sdzbzyh/uboot-qsdk12.5-build/tree/da755efd49df32f3e85d231745212674737feba5)。这是资料基线，不是当前工作分支；不得切换或修改 main。

| 根目录资料 | 已确认内容/用途 | 边界 |
|---|---|---|
| `pa220-spi-normal.img` | 16 MiB 正常 SPI 备份；已有独立只读取证，四个 OCTEON header 的界限和 CRC 有记录 | 报告中的哈希/静态布局不证明当前 live 芯片状态，更不授权写入；见 [SPI 取证](../../reports/pa220/P7-2/SPI-IMAGE-ANALYSIS.md) |
| `pa220-uboot-region.bin`、`pa220-uboot-disassembly.txt` | 分别为约 1.36 MB 的 U-Boot 区域文件和约 11.2 MB 的反汇编文本，可用于原机启动链、ABI、字符串和行为追溯 | 本轮仅核对仓库文件元数据，未逐条核验切片偏移、架构、符号、反汇编正确性或代码行为 |
| `stage1.dts`、`stage2.dts` | 已读取开头：前者 root model 为 `cavium,generic_spi_stage2`，后者为 `pan,pa-220` | 文件名与实际阶段名称不可机械对应；与 SPI 扫描中的 FDT 偏移/内容核对后才确定来源 |
| `spi-analysis-report.txt`、`binwalk-report.txt`、`binwalk-extract-report.txt`、`entropy-report.txt`、`strings-report.txt` | 既有 SPI、签名、字符串与熵分析材料，可辅助定位；本轮读取部分报告 | 这是已有报告，未重新独立执行提取；binwalk 签名不是格式或可执行性证明 |
| `emmc-fdisk.txt`、`emmc-info.txt`、`emmc-parted.txt`、`emmc-sfdisk.txt`、`emmc-wipefs.txt`、`pa220-mmcblk0.img.txt` | 已盘点的 eMMC 镜像摘要、DOS/MBR/EBR 分区及文件系统元数据；部分已与现场只读数据交叉核对 | 快照不能代替当前 live 状态；完整 29.6 GB 镜像不在本次根目录清单内，也不要求用户重新上传。见 [eMMC 验收](../../reports/pa220/P7-2/EMMC-DEVICE-ACCEPTANCE.md) |
| `README.md`、`LICENSE`、`build.sh`、`u-boot-2016/`、`staging_dir/`、`fg2000-aw9523-led.patch` | uBootKit/Qualcomm 工程、授权和构建输入；是功能审计参照 | Qualcomm 构建链和设备补丁不能直接作为 PA-220 OCTEON 构建或硬件驱动 |
| `.github/`、`scripts/`、`doc/`、`Figure_1.png`、`.gitignore` | 工作流、工具、发布说明、图示与仓库配置 | 有关单次工具输出须核查其输入版本、实际运行和边界 |

已有 SPI 报告记录输入镜像 SHA-256 `4899a1c5ed06e5eafbb8c92625a4afae14cad399806df13979fd2c70ee1ed922`，四个有效 header 位于 `0x0`、`0x1d80`、`0x10000`、`0x100000`；这是既有 Actions 取证的结论，本次未重新对二进制计算。先查既有证据，只有存在具体未解问题时才针对对应版本重新解包、反汇编或反编译。

## 2. PA-220 源码和文档仓库

仓库：[sdzbzyh/pa220-openwrt](https://github.com/sdzbzyh/pa220-openwrt)。本次读取到的 `main` HEAD 与当前锁定构建源码一致，均为 [`801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8`](https://github.com/sdzbzyh/pa220-openwrt/tree/801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8)。之后 HEAD 即使变化也不能静默更新本项目固定输入。

- `u-boot/PA220-README.txt`：PA-220 U-Boot 为 SDK 5.1.0 / U-Boot 2013.07 的 Stage 3，依赖原厂前级初始化；构建需要 OCTEON GCC 4.7。里面的 SPI 安装命令和地址仅供源码审计，**不是当前设备写入授权**。
- `u-boot/board/octeon/pa220/pa220_board.c`、`pa220.dts`、`u-boot/include/configs/octeon_pa220.h`：板级入口、设备树、启动和命令配置；联同固定 SDK 网络/存储实现逐项核查，不把 Linux 驱动行为当成 U-Boot 的自动证明。
- `docs/FEATURES.md`、`docs/BUILD.md`：板级功能、构建及 OpenWrt/kernel 补丁入口。注意其中部分是作者的 OpenWrt 设计和声称，并非本项目实机结论。Linux no-DDR 的说明不自动代表当前 U-Boot 使用同一模式；本项目历史实机报告记录过 U-Boot eMMC 为 8-bit DDR。
- `docs/INSTALLATION.md`、`RECOVERY.md`、`UPGRADING.md` 和 `openwrt/`：安装、恢复、Linux device tree、内核补丁和用户空间工具。安装指南明确涉及格式化/重分区、写 SPI 和擦除原系统；可作为风险与布局研究资料，**不得直接执行**。
- `openwrt/target/linux/octeon/patches-6.12/` 中的 coremask、AGL、MMC 和 watchdog 补丁可用于定位潜在兼容问题；其 Linux 运行时修复不等价于本项目 U-Boot 已经具备或需要相同补丁。

## 3. 外部 PA-220 文章

[Henry Essinghigh, Putting OpenWrt on a Palo Alto PA-220](https://essinghigh.dev/blog/putting-openwrt-on-a-palo-alto-pa-220)（2026-11-29 读取）。文章是独立作者的实验记录，不是本设备证明，也不是本项目的固定源码：

- 作者描述 CN7130、8 GiB、前面板 88E1680、独立 AGL MGT、EEPROM MAC 布局；可用于与板级源码及实机 PHY/MDIO 交叉核对。
- 作者报告旧 bootinfo `ext_core_mask`、Linux eMMC DDR52 和 watchdog handoff 问题；分别限定于作者的版本、操作系统与测试环境。对应本项目的 PAN-OS handoff 仍按 D-028 暂停，不能用文章结论直接标记已修复。
- 作者的原厂 U-Boot MMC 加速方案依赖特定版本的指令地址、CRC、内存补丁和环境记录，并明确警告不可盲目复制；不能用于我们当前构建或当前设备。
- 文章安装步骤会改写 eMMC 分区表、格式化和安装系统；不得执行，也不改变本项目保持原始分区及专项授权的要求。作者对网络吞吐和启动时间的测量不作为本项目验收。

## 离线分析与验证纪律

1. 先确定具体问题、固定输入仓库/commit、文件路径、大小与独立 SHA-256；追溯原始备份、切片与报告的关系，不从同名文件推断相同内容。
2. 必要时在隔离云环境或 GitHub Actions 只读分析备份的副本，设置时间/大小/输出限制；解包目标视为不可信数据，不运行其代码。保留命令、工具版本、哈希和必要的非敏感证据，避免将大文件或包含设备敏感信息的提取内容无审查提交仓库。
3. 区分反汇编、反编译推断、源码、静态格式验证和实际硬件证据；反编译结果不等价原始源码。不要把报告中的偏移、地址、型号或性能迁移到另一固件/设备版本而未经核对。
4. 固定 SDK 的 GitHub Release 元数据可读，但本次下载在重定向至 release asset 时返回 EOF，原因未确认，SDK 与校验文件均未取得。可考虑在能够下载并校验该资产的 Actions 环境完成目标构建；使用 Actions 前须明确其在本会话分支上触发并记录所测的精确提交，不把别的分支或旧产物的 PASS 当作本次通过。
5. 不触碰设备，不启动原厂 PAN-OS，不执行 `saveenv`、刷写、擦除或格式化；需要持久化操作时按阶段另行明确对象、范围、风险、备份及恢复方案并取得授权。
