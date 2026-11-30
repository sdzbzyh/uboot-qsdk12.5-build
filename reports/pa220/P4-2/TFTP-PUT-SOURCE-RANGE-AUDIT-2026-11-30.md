# P4-2 补充审计：TFTP PUT 源地址范围与数据外传（2026-11-30）

状态：静态审计完成，**未实现任何 PUT 修改，未在设备上执行任何 PUT**。
本文只记录固定 upstream 源码事实、Host 行为表征和后续验收门，供用户决策是否立项 PUT 加固补丁。

## 范围与方法

- 固定源：`sdzbzyh/pa220-openwrt@801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8`，
  经 GitHub API 逐文件取回（本机无 upstream checkout），置于 `/tmp/pa220-tftpput-audit/`。
- 行号均指该固定版本文件。当前生产补丁（0001/0002/P6-1A/B/C、0007–0010）的影响
  通过生成器脚本锚点与 pinned 源码交叉核对。
- Host 表征：`tests/pa220/tftp-put-audit/run.py`，对 pinned `load_block()` 建立
  隔离 harness（伪造 `memcpy`，宿主机不解引用任何被测地址），native 与
  ASan/UBSan 双模式运行。

## 审计输入 SHA-256（固定 upstream）

| 文件 | SHA-256 |
| --- | --- |
| `u-boot/net/tftp.c` | `ec6971ac97b1425dbe0c354895fa4a33289c0fef0beea39850a27b38b11fb4c7` |
| `u-boot/common/cmd_net.c` | `e887ec9a95a64251c6fd60aa63e9d0eefdd4ae9d8a58628569b06cdfa3f9e2ee` |
| `u-boot/net/net.c` | `693ec43e294b8e1baff325238d3a8df057e817596451655eb912b5f7c17ecee0` |
| `u-boot/common/cmd_bootm.c` | `1b35f0773c8137fc89ccd37d6166185311983bd8aee5403f7e6af74ea770267c` |
| `u-boot/include/configs/octeon_cmd_conf.h` | `0293c7a1c79b659ae5c75fe40ebd79b0527dff88398bf26a8603b216cd088c4c` |
| `u-boot/include/configs/octeon_pa220.h` | `119b0059d647cd30eb26c9ff16d9600f569d597ac97d34f8102c2a1265dabca0` |

`octeon_cmd_conf.h:20` 定义 `CONFIG_CMD_TFTPPUT`，PUT 代码按编译期常量参与构建。

## 调用链（固定源事实）

`do_tftpput`（cmd_net.c:44–58，恰 4 参数）→ `netboot_common(TFTPPUT)`
（cmd_net.c:179–264，case 4 于 221–229 行 `strict_strtoul` 解析
`save_addr`/`save_size`）→ `NetLoop(TFTPPUT)`（net.c:1258 派发）→
`TftpStart(TFTPPUT)`（tftp.c:768–777：`NetBootFileXferSize = save_size`、
`TftpState = STATE_SEND_WRQ`）→ WRQ/OACK → `STATE_DATA` 后每次 ACK 触发
`TftpSend()`（tftp.c:393–401 调 `load_block(TftpBlock, pkt, toload)`）→
`NetSendUDPPacket`（tftp.c:430–431）。

## 发现

### F-1（设计缺口 · 操作员输入无校验）PUT 源范围不经过任何加载范围校验

case 4 只做进制解析（`strict_strtoul` 拒绝非法十六进制，cmd_net.c:223–227），
`save_addr`/`save_size` 随后直接使用；整个 PUT 路径（WRQ/OACK/ACK/`load_block`）
没有任何 `octeon_load_range_check` 调用。GET 侧 `store_block` 的写入前置校验
（0001/0002）与 `tftp_get_reserve` 全范围预留（P6-1B）均只在 GET 分支生效。
操作员给错 size 即会把相邻 RAM（含 U-Boot 自身、保留块、先前加载的镜像内容）
整体外传。

### F-2（信息外传通道）`load_block` 从 `save_addr + offset` 读取并发上网络

tftp.c:218–229：

```c
ulong offset = ((int)block - 1) * len + TftpBlockWrapOffset;
ulong tosend = len;
tosend = min(NetBootFileXferSize - offset, tosend);
(void)memcpy(dst, (void *)(save_addr + offset), tosend);
```

读出数据进入 `NetTxPacket` 载荷并发给对端。PUT 是纯读/导出路径：不写 RAM、
不触 flash/eMMC/NAND（与 GET 写防护互补，互不影响）。

### F-3（无符号回绕）声明的 size 仅通过无符号减法参与截断

`NetBootFileXferSize - offset` 为 `ulong`（OCTEON N32 32 位）减法：当
`offset > 声明 size` 时回绕成极大值，`min()` 截回 `len`，结果是对
`save_addr + offset` 处一整个 `TftpBlkSize`（默认 512，OACK 可协商到 1468）
的越界读取。只有合法的"最后一个不足块"能被正确截短。

### F-4（对端可控参数）服务端可左右读取位置与块长

- ACK 块号：tftp.c:486–493，`TftpBlock = (unsigned short)(block + 1)` 无条件
  采纳线缆上的块号，`ack_ok` 只决定是否立即重发。恶意/失序服务端可把
  `TftpBlock` 推到任意 16 位值，使 `load_block` 读取
  `save_addr + (block-1)*blksize + wrapoffset`（可达声明末尾之上约
  65535×1468 ≈ 96 MiB）。
- OACK `blksize`：tftp.c:523–530 直接 `simple_strtoul`，无上限校验，同时决定
  每块 RAM 读取长度与包填充长度。
- 初始窗口：tftp.c:460–462 在 `STATE_SEND_WRQ` 期间不校验源端口，WRQ 发出后
  到 OACK 锁定 `TftpRemotePort`（tftp.c:517）之前，链路上任意主机发来的
  ACK/OACK 都被接受。隔离直连下唯一对端是操作员电脑，但非 MGT 隔离尚未验证。

### F-5（回绕推进无上限）PUT 无 save_size 约束的 wrap 终止

共享的 `update_block_number`（0002 补丁已加 64→32 位溢出中止）在 PUT 的 ACK
路径同样生效，但只拦 offset 的位宽溢出；只要服务端持续 ACK，wrap 每次
`TftpBlockWrapOffset += TftpBlkSize * 65536`（tftp.c:284–291），读取窗口继续
外扩；`offset` 与 `save_addr + offset` 均按 32 位回绕，可落到低地址别名区。

### F-6（重启路径无界）PUT 失败重启默认无限重试

`restart()`（tftp.c:262–269）对 PUT 无条件 `NetStartAgain()`（P6-1B 的
状态守卫只拦 GET_ACTIVE）；PUT 专属 ICMP handler（tftp.c:434–443）在
port-unreachable 时同样 `restart("TFTP server died")`。固定 net.c:589–631：
`netretry` 未设置时 `retry_forever = 1`，即超时重试耗尽或对端消失后默认无限
重启（每次 `eth_halt`/`eth_init`），仅 Ctrl-C 或显式 `netretry=no|once|<n>`
能停。`eth_try_another` 亦默认尝试其它网卡（`netsingle` 可禁）。

### F-7（次要怪癖）PUT 成功路径的缓存刷新与开机移交

- `netboot_common` 成功后 `flush_cache(load_addr, size)`（cmd_net.c:253）：
  PUT 时 `size` 是 `save_size`，但地址用的是 GET 语义的 `load_addr`
  （net.c:539–553 返回 `NetBootFileXferSize`），刷新的不是被导出的源范围。
- `bootm_maybe_autostart`（cmd_bootm.c:805–816）仅在环境变量
  `autostart=yes` 时才自动 `bootm`；默认返回 shell。叠加 0008（编译期去除
  `CONFIG_BOOTDELAY`/`CONFIG_PREBOOT`），PUT 完成不会触发 OS 移交。
- `netboot_update_env`（cmd_net.c:115–177）只写 RAM 环境，无 `saveenv`。

### F-8（范围确认）现有防护未被 PUT 绕过，也不覆盖 PUT

逐项核对：`octeon_load_range_check` 仅在 GET `store_block` 与
`tftp_get_reserve` 调用；P6-1A 元数据失效门在 `TftpWriting` 分支之外；
P6-1B 助手以 `TftpGetState == TFTP_GET_IDLE` 跳过非 GET；P6-1C 校验钩子
同理；0005 abort 钩子只挂在 `do_tftpb`。PUT 路径读到的数据不做任何
完整性/哈希展示，对端收到的即 RAM 原始内容。

## Host 行为表征（tests/pa220/tftp-put-audit/run.py）

对 pinned `load_block` 原文（SHA-256 校验后载入）运行 6 项检查，native 与
ASan/UBSan 均 **6 checks / 0 failures**（输出两遍为两模式各一次）：

1. 块 1/2 正常读取（offset 0/512，末块截短 88 字节）；
2. **F-3 复现**：块 3 offset 1024 > 声明 size 600，无符号减法回绕后请求整块
   512 字节读取 `0x20000400`；
3. **块 0 无 wrap offset 时负偏移复现**：读 `save_addr - 512`
   （`0x1ffffe00`）；
4. 正确 wrap offset（512×65536）下块 0 映射到上一 wrap 末块（`0x21fffe00`）；
5. 合法零长末块不发起读取。

harness 用伪造 `memcpy` 记录 `(源地址, 长度)`，宿主机从不解引用被测地址；
`-Wall -Wextra -Werror` 且 ASan/UBSan 干净，说明仅表征算术行为本身。

## 威胁与所有权定性（不做超出证据的推断）

- 主风险是操作员输入错误（F-1/F-3）：size 或地址给错即外传相邻 RAM 内容；
  泄漏内容经 MGT 直连链路只到达操作员主机，前提是"非 MGT 隔离"成立——该
  前提本身仍是 P4-7 未验收项。
- 次风险是链路对端失序/恶意（F-4/F-5）：在隔离两机链路上即操作员电脑本身；
  本审计不假设存在第三方攻击者，只记录协议面事实。
- F-6 与 P4-7 ping/ARP pending 风险同类：失败路径默认无限重启，占用网络与
  POW 输入循环，影响维护服务的恢复行为。
- 本审计不含任何实机 PUT 执行；未验证泄漏数据在真实链路上的实际字节序列。

## 后续选项（供用户决策，未实现）

1. **PUT 入口校验（最小改）**：case 4 解析后立即
   `octeon_load_range_check(save_addr, save_size)`，失败拒绝启动传输；
   并对 OACK `blksize` 设上限（≤ `TFTP_MTU_BLOCKSIZE`）。
2. **读取侧镜像防护（较大改）**：`load_block` 内做 wrap 感知的
   逐块范围校验，越界即 `NETLOOP_FAIL` 中止，防服务端推进（F-4/F-5）。
3. **重启有界化（与 F-6 一并考虑）**：PUT 失败路径显式
   `net_set_state(NETLOOP_FAIL)`，不再依赖 `netretry` 默认值。

任何实现都须沿用既有流程：pinned 源补丁生成器脚本、正逆 apply PASS、
Host 回归（含新 PUT 测试）、Actions 目标构建 + BIN SHA、实机 PUT 仅在用户
对该具体测试另行授权后进行，且抓包须覆盖成功与失败路径。

## 非声明

- 未证明真实设备上 PUT 会按上述任一序列外传具体内容（仅静态 + Host 表征）。
- 未评估 CN70xx 之外 Octeon 型号的地址归一化差异（本项目目标即 PA-220/CN70xx）。
- 未测 OACK blksize 协商在真实服务器上的行为；1468 上限值取自
  tftp.c:124–128 的编译期默认。
