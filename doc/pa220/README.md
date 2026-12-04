> **历史文档（最后更新 2026-11-30）。** 其中的状态、分支名和“不得 / 必须 / 禁止”只对当时的阶段有效，不是现行规则。现行规则见根目录 AGENTS.md，当前任务见 reports/pa220/K8/ 下最新的 RESUME 接续文档。

# PA-220 U-BootKit 项目文档

本目录是 PA-220 U-BootKit 移植项目的正式文档入口。项目目标是在 PA-220 原生 OCTEON U-Boot 上，系统评估并移植 uBootKit 中可适配的维护功能；不把 Qualcomm/IPQ 专有实现直接搬入 MIPS 平台。

## 首选入口

- [当前要求与执行顺序](CURRENT-REQUIREMENTS.md)：项目目标、安全边界、当前主线和后续阶段的现行索引。
- [资料索引与执行分工](SOURCE-REFERENCE-MAP.md)：main 根目录取证材料、固定 PA-220 源码、第三方文章及证据边界。
- [当前执行上下文](EXECUTION-CONTEXT.md)：恢复当前主线、最新交接和协作规则；文件内旧日期检查点保留为历史。
- [Web UI 设计目标](WEB-UI-DESIGN.md)：uBootKit Argon 风格参考、PA-220 页面规范与功能边界。
- [P6 RAM-only 接收计划](P6-PLAN.md)：接收生命周期、长度/校验/格式识别及实机测试安排。

## 文档索引

| 文档 | 内容 |
|---|---|
| [PROJECT.md](PROJECT.md) | 项目章程、目标、范围、仓库与版本基线 |
| [FEATURE-MATRIX.md](FEATURE-MATRIX.md) | uBootKit 功能分类、PA-220 适配性与验证状态 |
| [ROADMAP.md](ROADMAP.md) | 节点划分、依赖关系与完成条件 |
| [DECISIONS.md](DECISIONS.md) | 已确认的架构、安全和协作决策 |
| [TEST-PLAN.md](TEST-PLAN.md) | 编译、静态检查、RAM 启动及硬件验证策略 |
| [P5-2C 实机验收](../../reports/pa220/P5-2C/ACCEPTANCE.md) | HTTP/TCP 验收证据 |
| [P4-2 validator / TFTP guard 验收](../../reports/pa220/P4-2/IMPLEMENTATION.md) | RAM validator 与 DATA guard 的 Host/目标构建证据 |
| [P6-0 源码审查](../../reports/pa220/P6-0-SOURCE-REVIEW.md) | P6 源码审查和失败状态缺口 |

## 当前检查点

- 当前优先工作：P4-7 自动 MGT DHCP/HTTP 与串口 CLI 协作，尚未完成；参见 [当前要求](CURRENT-REQUIREMENTS.md)和 [P4-7 工作记录](../../reports/pa220/P4-7/WORK-STATUS.md)。
- P6-1A/B/C 软件门及 P6-B 实机矩阵已有后续验收记录；不能再以旧版“P6-1A 是下一项”作为当前计划。各项证据见 [执行上下文](EXECUTION-CONTEXT.md)及 P6 报告。
- 本文不重复历史验收数字；Host、目标构建和实机结果分别以各自正式报告为准。HTTP 服务已有的验收不等于 P5-3 前端布局验收已完成。

## 状态约定

- **已确认**：有源码、配置、历史提交或明确硬件资料支持。
- **已实现-待验证**：代码已存在，但尚无足够构建/实机证据。
- **可适配-待实现**：平台能力和设计路径初步成立，尚未完成实现。
- **需研究**：依赖硬件、协议、内存布局或闭源启动阶段的进一步调查。
- **不适用**：依赖 Qualcomm/IPQ 专有硬件或启动机制，不能直接作为 PA-220 功能移植。
- **实机验证通过**：必须附设备、镜像版本、步骤和原始结果；仅编译通过不算。

历史阶段记录保留为审计轨迹。新会话以“当前执行上下文”为入口，不需要重复复述已经确认完成的阶段。
