# P9-1：uBootEnter 兼容的网络中断恢复入口

- 日期：2026-11-29
- 状态：PLANNED；未实现、未构建、未实机验收。
- 参考：[chenxin527/uBootEnter](https://github.com/chenxin527/uBootEnter)。已检查 README 和 uBootEnter.py。

## 协议兼容

- Ethernet 目标 MAC：FF:FF:FF:FF:FF:FF。
- IPv4 目标：255.255.255.255。
- 请求：UDP dst port 37541，payload 精确为 `UBOOT:ABORT`。
- 回复：UDP dst port 37540，payload 精确为 `UBOOT:ABORTED`。
- PC 工具约每 300 ms 重发，并通过 HTTP `/version` 检查 Web 服务。

## 实施位置与依赖

本功能属于 P9 启动管理与恢复，不插入当前 P4-7 主线。实施顺序为：P4-7 自动维护服务/CLI 协作完成，P4 其余网络验收与 P5-3 Web 实机验收完成，P6/P7 主体功能闭环后，进入 P9-1；在 P11 集成回归/发布前完成其软件与实机验收。

## PA-220 适配边界

1. 仅在经验证的 MGT `octrgmii0` 接口接收，不在前面板业务端口或任意当前 ethact 上监听。
2. 使用 PA-220 U-Boot 2013.07 旧 NetLoop/UDP 能力；不移植 uBootKit/IPQ 的 net_abort.c、HTTPD、网络驱动或板级代码。
3. 与 P4-7 维护事件循环统一管理 Ethernet RX、UDP handler、timeout handler 和网络缓冲区所有权；不得双重 eth_rx 或覆盖正在使用的全局 handler。
4. 触发仅取消当前 autoboot，并进入本机 U-Boot 维护入口；不开放远程任意 CLI、hush、webterm、HTTP 命令执行、环境保存或刷写。
5. 原协议没有认证。必须限定 MGT 接口与短时 autoboot 窗口，提供可审查的启用/关闭策略、状态日志和失败回退。不得默认扩展到业务网口。

## 验收

- Host：合法/错误 payload、端口、长度、非目标接口、重复包、窗口外数据、回复包、handler 清理和 autoboot 状态。
- Target：固定 Cavium SDK 5.1.0，OCTEON object、N32 link、完整 U-Boot build。
- RAM-only 实机：uBootEnter 工具触发成功、收到 ACK、`/version` 可访问、串口 CLI 可用、P4-7 DHCP/HTTP 不受破坏；未触发时正常 autoboot 行为不变。
- 归档威胁模型、测试日志、镜像 SHA-256 和现场证据。

本计划不将 uBootEnter 原项目的无认证触发解释为安全认证。协议兼容与远程权限隔离必须同时满足。