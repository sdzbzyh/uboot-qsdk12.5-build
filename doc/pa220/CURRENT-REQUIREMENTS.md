# PA-220 项目当前要求与执行顺序

本文是当前工作要求的索引，不替代决策记录和逐项验收证据。检查基线：`473a1a9c60ed7974d0092801cbcc6036ed88b315`；后续实现与测试以本分支工作区及对应报告为准。仓库其他文档包含追加式历史检查点，旧日期的“当前”“下一步”及阶段状态不应脱离上下文使用。

## 项目目标与平台

- 最终逐项评估并实现所有可适配 PA-220 的 uBootKit 功能；高风险功能另行设计、验证和授权，不因当前只读阶段而从最终范围中省略。云端负责研究、实现和构建，用户负责实机测试及云端无法完成的操作；资料与分工见 [SOURCE-REFERENCE-MAP.md](SOURCE-REFERENCE-MAP.md)。
- 在 PA-220 原生 OCTEON III / MIPS64 BE / N32、U-Boot 2013.07 上适配维护能力；不直接移植 IPQ 平台驱动或硬件代码。
- 固定 PA-220 源码 `sdzbzyh/pa220-openwrt@801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8`；使用 Cavium SDK 5.1.0 / GCC 4.7.0，入口 `build-pa220.sh`，不得混用 Qualcomm `build.sh`。构建与补丁规则见 [执行上下文](EXECUTION-CONTEXT.md)。

## 当前主线：P4-7

进入 U-Boot **CLI** 后自动提供 MGT DHCP 和只读 HTTP，维护电脑无须先输入串口命令；串口输入和命令执行仍可用（[D-029](DECISIONS.md)）。这不等于改变正常 autoboot 流程：现有 `board_enter_cli()` 在 autoboot 被中断或失败后调用；P9-1 另行处理网络中断 autoboot。

- 只允许已确认的物理 MGT `octrgmii0`；拒绝其他接口回退。默认候选服务地址 `192.168.1.1/24`、地址池 `.100-.107`，允许经校验的运行时配置；测试须直连或使用隔离 VLAN，U-Boot 无法阻止共享二层网络中其他 DHCP 服务器向 PC 广播。
- 不把现有阻塞式 `pa220 web dhcpd` 塞入 `preboot`。需要非重入的 start/poll/stop 生命周期、CLI 空闲轮询、失败回退、可观察的状态/停止/恢复，以及与 NetLoop 等网络操作的明确互斥。保留现有板级 CLI LED 行为。
- 先 Host（包括启动失败、串口优先、命令嵌套、生命周期、DHCP/HTTP 和网络所有权），再 Cavium 对象/N32/完整链接及符号审计，最后 RAM-only 实机验收自动 DORA、Web、CLI 和重连。P4-7 实验构建已接入自动服务及协作式 CLI，但网络资源独占尚未证明、尚无本次设备验收；不得将构建通过视作功能验收。具体限制与验证结果见 [P4-7 工作记录](../../reports/pa220/P4-7/WORK-STATUS.md)。
- 历史实机 DORA/Web PASS 仅限手动启动服务；由于缺少对应启动前快照，不能声明该次环境变量精确恢复。证据：[P4-6 设备记录](../../reports/pa220/P4-6/DEVICE-TEST-PLAN.md)。

## eMMC 识别与用户选择

按 [D-031](DECISIONS.md)，最终产品应展示可核验的 eMMC 设备、健康、分区表及相关状态，并由用户显式选择可行的处理与安装方式、目标或取消；未知字段必须标 UNKNOWN。默认不更改现有分区和数据。现有 P7 分区盘点和 dry-run 是基础，**不是**完整的用户选择界面或可执行安装器；目前没有 approved manifest，仍保持 `UNMAPPED` / `actions=NONE`。任何持久化写入仍需单独设计及明确授权。

## 后续顺序与功能边界

按 [D-032](DECISIONS.md)（2026-11-30）采用先完成后完美的竣工优先策略：不阻塞主线的验收项记入 [COMPLETION-PLAN.md](COMPLETION-PLAN.md) 延后清单，竣工后处理；安全边界与证据分层规则不变。

1. P4-7；之后完成 P4 DHCP Client/Ping 成功、超时和恢复验证及 TFTP PUT 源范围审计（其中超时/恢复验证与 PUT 加固实现已按 D-032 延后）。
2. P5-3 桌面/移动端浏览器验收；完成 P6/P7 适用功能及矩阵闭环。已有各子项 PASS 不代表整个项目完成。
3. P9-1 uBootEnter 协议兼容的网络中断入口，使用 MGT、短窗口并与维护循环共享网络所有权。协议无认证，不能视为安全认证；不得开放远程 CLI。见 [P9-1 计划](../../reports/pa220/P9-1/UBOOTENTER-COMPATIBLE-RECOVERY-PLAN.md)。
4. P8 eMMC 安装事务和 P10 SPI 维护是独立高风险阶段，不能被静默跳过；需各自设计、备份/恢复方案和明确授权。适用功能、风险和授权状态逐项明确后再进行 P11 集成回归/发布。

## 安全与验收

- 按 [D-028](DECISIONS.md)，U-BootKit 主体竣工前暂停 PAN-OS/Linux handoff，不执行 `bootoctlinux`、`run bootcmd` 等原厂 Linux 启动路径。
- 早期实机操作只读或 RAM-only；不执行 `saveenv` 或 SPI/eMMC/NAND/EEPROM/CPLD 持久化写入、擦除、格式化和安装。任何持久化操作须针对具体对象、范围、风险和恢复方案另行获得授权。
- 已有源码、Host、目标构建和实机证据分别记录，不能互相替代；不得把历史其他镜像的测试套用于新镜像。新设备测试须先完成对应软件门并核对现场状态。
- 维护服务和网络中断功能不得暴露远程任意命令、未审查的写接口或未授权刷写。P5-3 页面验收不代表开放写操作。
