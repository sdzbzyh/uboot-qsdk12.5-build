> **历史文档（最后更新 2026-12-01）。** 其中的状态、分支名和“不得 / 必须 / 禁止”只对当时的阶段有效，不是现行规则。现行规则见根目录 AGENTS.md，当前任务见 reports/pa220/K8/ 下最新的 RESUME 接续文档。

# PA-220 U-BootKit 竣工计划（2026-11-30，含 D-033 范围修正）

依据用户 2026-11-30 两条指示（[D-032](DECISIONS.md)、[D-033](DECISIONS.md)）：
**先完成，后完美**——以最短路径达到可交付竣工；不阻塞主线的问题记入延后清单。
**竣工产物性质**——最终交付是一个可写入 SPI flash、正常烧录、正常可用的 U-Boot；
saveenv/持久化写入只是阶段性安全边界，不是永久禁令；Web 界面与 uBootKit 原版相同；
eMMC 安装支持用户在页面中选择重新分区/分区大小/安装位置，不重分区时从正确分区引导系统。

安全纪律保留：每次具体破坏性设备操作（SPI/eMMC 写入、擦除、分区）执行前，仍逐项向用户
公布对象、地址/范围、备份与恢复方案并经确认后执行；不做未告知的写入。

## 竣工定义（Finish Line）

满足以下全部条件即宣布项目竣工：

1. **可交付镜像**：最终 U-Boot 完成固定源构建（Actions BIN SHA 记录），经用户授权会话
   写入 SPI flash 并从 flash 正常启动；`saveenv` 等持久化能力按最终产品形态开放并验证。
2. **Web 界面与 uBootKit 相同**：按 [UI 同款研究](../ui-reference/UI-PARITY-SOURCE-STUDY.md)
   移植 Argon 风格资产（侧边导航/i18n/主题/卡片），服务端支持 gzip 静态资源多分段响应；
   桌面/移动浏览器实机验收。
3. **P8 eMMC 安装完整功能**：固件解析 + dry-run + 页面安装选项（是否重新分区、分区大小、
   不重分区时的安装位置选择），不重分区时安装后能从正确分区引导系统；每步有确认与
   失败回退设计；实机安装测试在用户逐项授权后进行。
4. **P9-1 uBootEnter 兼容入口**：实现 + 目标构建 + 实机验收。
5. **P4-7 以成功路径证据 + 已记录风险关闭**（失败路径加固延后）。
6. 功能矩阵每行有最终结论（`实机通过` / `已实现-待授权` / `延后（D-032）` / `不适用`）。
7. **P11 集成回归报告、发布产物（镜像 SHA-256）、用户文档与已知限制清单**发布。

## 关键路径与分工

| # | 工作项 | 负责方 | 状态 |
|---|---|---|---|
| K1 | P9-1 实现：MGT UDP 37541/37540 uBootEnter 兼容、autoboot 取消、与维护循环共享网络所有权；Host 测试 + Cavium N32 构建（Actions） | 云端 | **完成（2026-11-30 实机验收，见 P9-1/DEVICE-ACCEPTANCE-2026-11-30.md）** |
| K2 | Web 服务端多分段响应 + gzip 静态资源框架（前置工程，承载 UI 移植） | 云端 | **完成（2026-11-30，实现+Host+双构建；资产为占位集，实机浏览验证并入 K6）** |
| K3 | UI 同款移植：fsdata 资产（uBootKit 原件 7 文件 + main.js 最小导航适配）、uBootKit 形状端点 /version /sysinfo /network/info /syslog/poll、写类端点 fail-closed 404；导航/i18n/主题与 uBootKit 视觉一致 | 云端 | **完成（2026-11-30，实现+Host+双构建；实机浏览器对比验收并入 K6）** |
| K4 | P6 上传页 + RAM 接收/校验闭环（HTTP 上传后端 + validator gate）：/upload multipart 排水进 RAM（loadaddr，64MB cap）、校验闭环（长度/框架/ELF 识别）、firmware.html 资产页、/result 刷写步骤留待 K5 不虚设 | 云端 | **完成（2026-11-30，实现+Host+双构建；实机上传验证并入 K6）** |
| K5 | P8 安装功能：解析/dry-run/manifest 确认流 + 安装选项（重分区/大小/位置/引导选择）引擎与页面 | 云端 | **实现完成（2026-11-30，实现+Host 全回归；实机 dry-run 验证并入 K6；安装执行属 K6+ 逐项授权）** |
| K6 | 最终设备会话 A：P5-3 浏览器验收 + P9-1 触发验收 + K4/K5 实机验证（RAM-only）。P9-1 触发验收已提前完成（2026-11-30，设备侧三验收门 PASS） | 用户 | **完成（2026-12-01，12/12 PASS：48MB 真机上传 ELF 识别、/result dry-run 逐字段核验、/api/storage 与 P7-3A 一致、405 门、slot 跨连接持久；移动端豁免、P4-7 跳过按用户指示；见 reports/pa220/K6/IMPLEMENTATION.md）** |
| K7 | 设备会话 B（授权写入）：最终镜像写入 SPI flash（0x250000 窗口，D-035）+ flash 启动验证 + saveenv 能力验证 | 用户（逐项授权） | **✅ 完成（2026-12-01，用户宣布）**：修正 1/2/3 闭环、product BIN 全长重烧 0x16FB88 成功、flash 首启+saveenv 持久化+回归验收全过；证据 reports/pa220/K7/evidence/ |
| K7.5 | Web 备份端点（SPI 全量/区间 + eMMC 分区级只读导出，uBootKit backup 同款移植 + 动态流式响应） | 云端 | **进行中（2026-12-01 启动）**：设计=reports/pa220/K7.5/IMPLEMENTATION.md；参考=u-boot-2016/failsafe/modules/backup.c + ui-reference/backup.html |
| K8 | 设备会话 C（授权写入）：eMMC 安装实测（用户所选方案）+ 从安装分区引导验证 | 用户（逐项授权） | K7 后 |
| K9 | P11 集成回归报告、发布产物与已知限制清单 | 云端 | K8 后 |

P4/P6/P7 矩阵收尾随各阶段并行完成（K2–K5 的每一项都附带 Host 回归与 Actions 构建）。

## 设备会话规划（最小化用户时间）

- **会话 A（RAM-only）**：加载测试镜像后依次完成 P5-3 桌面/移动浏览器验收、
  uBootEnter 工具触发（`UBOOT:ABORT` → `UBOOT:ABORTED` → `/version`）、
  P4-7 自动 DORA/Web/CLI 重连回归。
- **会话 B（SPI 写入，逐项授权）**：先备份 SPI 相关区域（读回校验），再按公布地址写入
  最终镜像，断电重启验证 flash 启动；随后验证 `saveenv` 持久化（写入/读回/复位加载）。
- **会话 C（eMMC 安装，逐项授权）**：先只读盘点与备份设计确认，再按用户在页面中选择的
  方案执行（重分区或不重分区+指定位置），完成后验证从安装分区引导系统；失败回退方案
  在执行前公布。

## 延后清单（竣工后处理，D-032；D-033 修正后）

| 项 | 现状与风险 | 证据位置 |
|---|---|---|
| ping 超时/ARP pending 失败路径加固与验证 | 成功路径有实机抓包；超时残留 pending 可能阻止服务恢复，可用性风险 | reports/pa220/P4-7/physical-evidence/NETLOOP-PING-FIXED-ANALYSIS.md |
| TFTP PUT 源范围加固实现 | 审计完成（F-1~F-8）；安装走 HTTP 上传，不阻塞 K4/K5 | reports/pa220/P4-2/TFTP-PUT-SOURCE-RANGE-AUDIT-2026-11-30.md |
| 非 MGT 隔离、POW/网卡独占、串口时延上界证明 | 隔离直连下风险可控；共享网络场景未验证 | P4-7 WORK-STATUS |
| 未复现的偶发 HTTP 超时根因 | TIME_WAIT 修复后未再出现；根因未定位 | HTTP-ACTIVE-CLOSE-ANALYSIS.md |
| PAN-OS 3.10.87 用户空间启动停滞 | 已按 D-027 列为竣工后遗留项 | DECISIONS.md D-027 |
| PC uBootEnter 工具阶段 3（/version 轮询）超时 | 静态 IP 下阶段 2/3 通过、设备侧 HTTP 服务已运行；PC↔服务交互问题（前缀判定/时序/单连接兼容性待查），不影响设备侧验收 | reports/pa220/P9-1/evidence/p9-1-tool-output.txt |
| PC uBootEnter 工具 DHCP 模式停留阶段 1 | 设备端仍被中断且串口确认回复；PC 侧接口选择/裸 socket 监听问题 | 同上 |
| P9-1 触发路径 Wireshark 抓包与工具原始输出存档 | 串口证据已充分验收；原始 pcap/截图待补传 | reports/pa220/P9-1/evidence/README.md |

不再延后（D-033 纳入竣工范围）：P8 eMMC 安装执行、P10 SPI 维护与最终镜像 SPI 写入、
`saveenv`/持久化能力开放、Web 安装/上传页面。它们按关键路径 K5–K8 与逐项授权推进。

不变硬约束：证据分层记录（源码/Host/目标构建/实机）、固件解析与写入前校验、
失败回退设计、每次破坏性操作前告知并确认、不开放无审查的远程任意命令。
这些是质量与安全属性，不属于可延后的"完美项"。
