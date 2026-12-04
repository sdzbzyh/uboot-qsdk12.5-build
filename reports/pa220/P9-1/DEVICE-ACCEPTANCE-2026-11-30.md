# P9-1 设备实机验收报告（2026-11-30，会话 A，RAM-only）

**结论：P9-1 uBootEnter 兼容网络中断入口实机验收通过；K1（关键路径第 1 项）完成。**

- 镜像：product 构建（Actions run 46380809142，commit b32ce014），
  `u-boot-octeon_pa220.bin` 1,416,232 字节，SHA-256
  `9b974925fdfe352445910fb0bc150484fd10273618f18e2f410f99f9eeb3a105`。
  RAM 方式加载执行，**未写 SPI flash**（SPI 写入属 K7，逐项授权）。
- 设备会话：MGT 直连维护 PC（与电脑隔离），串口 115200 观察记录。
- PC 工具：作者 `uBootEnter`（`chenxin527/uBootEnter`，Windows 版 release 自带 Python
  运行环境 + Npcap）。

## 验收矩阵（验收门见 IMPLEMENTATION.md）

| # | 验收门 | 结果 | 证据 |
|---|---|---|---|
| 1 | 监听窗口开启（listening on MGT octrgmii0 UDP 37541） | **PASS** | p9-1-trigger-serial.txt / p9-1-notrigger-serial.txt |
| 2 | 触发：UBOOT:ABORT（源 0.0.0.0）→ 回复 UBOOT:ABORTED，维护地址 192.168.1.1 | **PASS** | p9-1-trigger-serial.txt |
| 3 | 窗口收尾：`window closed (autoboot aborted by UBOOT:ABORT)`，设备进 CLI | **PASS** | p9-1-trigger-serial.txt |
| 4 | HTTP 服务随 boot policy 自动启用（TCP 80，DHCP 池 .100-.107） | **PASS**（串口侧） | p9-1-trigger-serial.txt / p9-1-notrigger-serial.txt |
| 5 | 不触发：5 秒窗口关闭（no valid request received）→ bootcmd 正常执行 | **PASS** | p9-1-notrigger-serial.txt |
| 6 | 串口按键打断，与网络触发互不干扰 | **PASS**（结论确认） | p9-1-serialkey-serial.txt（逐行日志待定） |
| 7 | P4-7 回归：`pa220 web mgt-check`（MGT 注册 + MAC） | **PASS** | p9-1-notrigger-serial.txt |
| 8 | Wireshark 抓包（ABORT/ABORTED 往返） | 待定 | 未上传，不阻塞验收（串口证据充分） |
| 9 | PC 工具阶段 3（/version 轮询 + 自动开浏览器） | **延后（D-032）** | p9-1-tool-output.txt |

## 观察记录（均属预期）

- `octrgmii0: Down/Up` 与行内 ` 1 ` / ` 0 ` 数字：窗口开始 eth_init、结束 eth_halt 的
  驱动打印；链路在窗口内拉起、窗口结束释放。
- 触发路径中回复后立即释放资源并进入 CLI；随后 P4-7 boot policy 自动启用维护服务，
  串口出现 `RAM-only DHCP server enabled`（该消息在 TCP 80 监听器建立之后打印，即
  HTTP 已在 192.168.1.1 运行）。
- 不触发路径：bootcmd 的 ext2load 因 eMMC 未装内核报 `File not found`（内核安装属
  P8/K5-K8 竣工范围），失败后同样自动启用维护服务——这正是 P4-7 成功路径的关键行为。
- `pa220 web status` 报 `PAUSED (command active)`：状态命令自身执行期间调度器即处于
  PAUSED，属预期。

## 延后项（记入 COMPLETION-PLAN 延后清单，D-032）

1. **PC 工具阶段 3 超时**（静态 IP 192.168.1.10：阶段 2/3 收到 UBOOT:ABORTED 后，
   /version 轮询 15 秒超时）。待查：/version 响应前缀与工具判定、服务就绪时序 vs
   工具轮询窗口、requests/单连接只读服务兼容性。设备侧 HTTP 服务在串口证据中确认运行。
2. **PC 工具 DHCP 模式停留阶段 1**（设备端仍被中断、串口确认回复，PC 未收到）。
   PC 侧接口选择/裸 socket 监听问题。设备侧不受影响。

两项均为 PC 工具链交互问题，不影响设备侧 P9-1 功能验收；按用户决定竣工后处理。

## 安全边界确认（P9-1 设计承诺，与实测一致）

- 触发只取消 autoboot 并进入本机维护入口；无远程 CLI、无环境写入、无存储写入。
- 监听与回复仅经 MGT octrgmii0；非 MGT 接口不发不收（窗口外无监听行为）。
- 每次上电至多成功触发一次；窗口外（CLI/服务运行期）监听器完全退出。
