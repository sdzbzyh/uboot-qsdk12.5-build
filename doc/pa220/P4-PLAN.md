> **历史文档（最后更新 2026-11-30）。** 其中的状态、分支名和“不得 / 必须 / 禁止”只对当时的阶段有效，不是现行规则。现行规则见根目录 AGENTS.md，当前任务见 reports/pa220/K8/ 下最新的 RESUME 接续文档。

# PA-220 P4 计划：网络维护基础

> 当前 P4-7 要求及工作进展以 [当前要求](CURRENT-REQUIREMENTS.md)和 [P4-7 工作记录](../../reports/pa220/P4-7/WORK-STATUS.md)为准；下方按时间保留历史记录，其中 P4-2 时的“实际接收未完成”不代表 P6-B 的后续实机验收状态。

- 历史 P4-2 检查点：**IN PROGRESS — P4-2 validator Host 42/161 + OCTEON full link PASS；TFTP guard Host 14/64 + tftp.o target compile PASS；当时实际接收与 DHCP/Ping 实机验证未完成**
- 启动日期：2026-11-19
- 集成分支：`feature/pa220-ubootkit-web`
- PA-220 固定源码：`IronDemiGod/pa220-openwrt@801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8`
- uBootKit 固定审计基线：`chenxin527/uboot-qsdk12.5-build@9ce315735ac88fd0a7c7697bc527a8616ed0a972`
- 前置阶段：P1/P2/P3 按用户本次明确指令视为已完成；本次不重做 P3 历史证据审计，直接推进 P4。

## 1. 目标

在 PA-220 MGT 网口建立可复现的基础网络维护能力，优先复用 PA-220 自带的 DHCP Client 和 Ping；确认 TFTP 既有实现、配置与接收边界，避免将 IPQ 平台代码或未经验证的任意 RAM 写入路径带入 PA-220。

## 2. 首批源码审计结论

| 功能 | PA-220 固定源码状态 | 决策 |
|---|---|---|
| DHCP Client | `CONFIG_CMD_DHCP`、`DhcpRequest/DhcpHandler`、`dhcp` 命令已存在 | 复用旧实现；验证配置、autoload 与运行时环境副作用 |
| Ping | `CONFIG_CMD_PING`、`ping.o`、`ping` 命令已存在 | 复用旧实现；验证 NetLoop、ARP/ICMP、超时退出行为 |
| TFTP GET | 已存在；接收 block 经 `store_block()` 写入 RAM | 保留代码但禁止接收实测，直到 validator 接入 |
| TFTP Server | 已存在 WRQ 接收服务；DATA 经 `store_block()` 写入 RAM | 禁止启动/开放，直到 validator 接入 |
| TFTP PUT | 已存在；读取指定 RAM 源地址并向远端发送 | 暂不测试；后续另审源地址范围/信息泄漏风险 |
| uBootKit TFTP 新实现 | 含 IPQ806X/SDRAM/FDT/TrustZone 边界假设 | 不直接移植；只借鉴协议/健壮性设计 |

## 3. 工作批次

### P4-1：现有 DHCP Client / Ping 收敛
- 核实最终 PA-220 `.config` 对 `CONFIG_CMD_NET`、`CONFIG_CMD_DHCP`、`CONFIG_CMD_PING` 的实际启用状态。
- 核实 MGT 设备 `octrgmii0` 的驱动注册、ethact/ethprime 选择与 NetLoop 初始化/退出路径。
- 注意 `eth_initialize()` 会按 `ethprime` 选择设备并同步 `ethact`；若指定名称未注册，`ethact` 可能被改写为实际当前设备。旧版命令是否支持 `eth list` 不预设，优先读取启动枚举日志及 `printenv`。
- DHCP 仅做客户端地址获取；测试前确认 `autoload=n`，避免 DHCP ACK 后自动启动 TFTP 下载。
- 记录 DHCP 对 RAM 环境的更新（ipaddr/serverip/gatewayip/netmask/dnsip/bootfile）；不执行 `saveenv`。
- Ping 使用已知可达的本地网关/维护主机；记录成功、失败和超时行为。Ping timeout 当前会调用 `eth_halt()`，需要观察接口是否正常恢复。
- 构建状态、网口实机状态分开记录；不得将配置存在写成实机通过。

### P4-2：TFTP 发送/接收路径审计与安全门
- 审计 TFTP GET、TFTP Server 的每个 DATA block 写入点及终止 block/重传/block-wrap 路径。
- 先设计并实现统一 `octeon_load_range_check(uint64_t addr, uint64_t len)`，再考虑接收启用。
- validator 必须先做 checked-add/checked-multiply，拒绝零长度/溢出/回绕/越界；统一地址域并规范化 cached/uncached/physical alias。
- `__tmp_load` named block descriptor 是权威边界；必须证明 descriptor 的物理范围、可写 alias 和 U-Boot/stack/heap/exception/FDT 等保留区不重叠。
- 每个 TFTP block 在 memcpy 前验证完整目标区间；不能只在开始时检查 base 或只在最后检查 newsize。
- `CONFIG_SYS_DIRECT_FLASH_TFTP` 必须在最终配置中确认关闭；任何 flash_write 路径不属于本阶段允许范围。
- 同一 validator 设计需为后续 HTTP payload reservation/TCP chunk、ELF PT_LOAD 提供一致接口。

### P4-3：TFTP 安全接收验证（仅在 P4-2 完成后）
- 仅使用明确批准的 RAM 测试区域和短小测试文件。
- 覆盖 block 边界、最后短 block、超长文件、block wrap、超时/重传和目标区间拒绝。
- 只允许 RAM 写入；禁止 saveenv、SPI/eMMC/NAND/CPLD/EEPROM 写入。

## 4. 运行时验证安全前提

- DHCP 运行前确认 `autoload=n`；若不是，先在 RAM 环境设为 n，绝不保存环境。
- DHCP/Ping 会初始化/停止网卡并改变网络运行时状态；在串口维护窗口执行，不与其他网络服务并行。
- 先只测 DHCP Client 和 Ping；不要运行 `tftpboot`、`tftpsrv`、`tftpput`。
- 不把 `0x81000000` 当作默认安全上传缓冲区；它是原厂 Stage3 镜像加载地址。
- 未证明 RAM validator 前，所有 TFTP/HTTP/ELF 接收均保持 BLOCKED。

## 5. P4 完成标准

1. DHCP Client 与 Ping 的 PA-220 编译配置、命令入口、网络主循环及退出行为有源码证据。
2. DHCP 在 `autoload=n` 下完成客户端地址获取，不触发 TFTP；RAM 环境变化可解释且未保存。
3. Ping 对可达/不可达目标的成功/超时路径有串口证据，接口状态可恢复。
4. TFTP GET/Server 接收路径完成逐 block 边界审计；validator 先于接收功能启用。
5. TFTP PUT 的 RAM 源地址边界与数据外传风险有独立结论。
6. 每批更新测试计划、源码审计报告和串口日志；提交后从远端回读核验。

## 6. 当前未完成

- 本计划创建时仅完成 P4-1/P4-2 的首轮源码审计；未构建新代码、未执行 DHCP/Ping 网口实测。
- TFTP validator 未实现；任何 TFTP 接收/上传测试均禁止。


## 7. P4-1 第二批源码审计（2026-11-19）

第二批静态审计已完成，详细证据见 `reports/P4-1-NETWORK-DRIVER-NETLOOP-AUDIT-2026-11-19.md`。

已确认：
- 板级头文件启用 `CONFIG_OCTEON_SGMII_ENET`、`CONFIG_OCTEON_QSGMII_ENET`、`CONFIG_OCTEON_MGMT_ENET`；`octeon_cmd_conf.h` 在未定义网络禁用宏时启用 `CONFIG_CMD_NET`、`CONFIG_CMD_DHCP`、`CONFIG_CMD_PING`。
- `cpu_eth_init()` 的 AGL/SGMII 内置接口注册链和 `octrgmii0` 命名条件已定位。专用 management-port 初始化路径创建的是 `octmgmt0`，不可与 AGL 的 `octrgmii0` 混淆。
- DHCP ACK 在 `autoload=n` 时只完成客户端配置；NetLoop 结束时停止网卡，命令层将协商参数写入 RAM 环境，不调用 `saveenv`。
- Ping 成功路径和 10 秒超时路径都会停止网卡；超时显式调用 `eth_halt()`。后续实测必须验证下一次命令能否重新初始化接口。

尚缺证据：
- GitHub 固定源码中没有最终构建目录的 `.config` / `include/autoconf.mk` 快照，故最终编译配置状态标记 **EVIDENCE MISSING**，不能仅凭头文件宏声称最终构建配置已实证。
- 运行时 `autoload`、`ethact`、`ethprime`、`disable_networking` 和实际设备列表尚未串口只读确认。
- DHCP/Ping 尚未在网口实机验证。

下一步从已有构建目录只读提取配置快照（不重新构建），随后串口读取网络环境和设备列表；只有明确确认 `autoload=n` 后才进行 DHCP-only 测试。TFTP GET/Server/PUT 仍不执行。


## 8. 当前执行暂停（2026-11-19 最新用户指令）

此前 10:19–10:22Z 的提交重新将 P4 标记 IN PROGRESS，并记录两批 P4-1 固定源码静态审计；这些文件保留为历史文档，但不构成 P4 实际功能移植/构建/网口实测。

当前任务最新明确要求：P3 全历史会话审计、证据补录、仓库对照和最终归档完成之前，不得宣布 P3 COMPLETE，也不得开展 P4 实际开发。故本计划当前状态重新设为 **PAUSED**。P4-1 既有静态审计结果不删除、不扩展；不执行读取本地构建目录、DHCP/Ping 或任何 P4 后续步骤，除非未来用户明确重新授权。


## 9. P4 执行恢复与当前工作分解（2026-11-19）

本节按用户 2026-11-19 最新明确指令更新，优先于本文件第 8 节此前的 PAUSED 状态。用户已明确决定不重做 P3 历史审计，直接按 P4 既有进度继续；因此当前 P4 状态恢复为 **IN PROGRESS**。这不修改 P3 历史记录，也不代表 P4 实测已通过。

当前执行顺序：
1. **P4-1 最终构建配置证据**：复用已有构建目录/日志，确认最终网络 CONFIG 选项及 Ethernet、DHCP、Ping、TFTP 编译条件；不重新构建。
2. **P4-2 Ethernet 实际注册证据**：区分驱动源码存在、对象/命令实际编入、运行时设备注册成功；确认设备名称、ethact/ethprime 选择、多个设备及初始化错误/降级。
3. **P4-3 DHCP-only 实机验证**：仅在 P4-1/P4-2 前置条件满足且再次确认 autoload=n 后执行；记录 RAM 环境前后差异，不执行 TFTP。
4. **P4-4 Ping 实机验证**：依次覆盖成功、超时及超时后接口恢复；保留完整串口输出。
5. **P4-5 最终归档**：更新阶段报告、实机日志、证据等级、未解决问题和下一阶段入口。

已由用户提供、不得重复索取的证据：
- 有效配置头：CONFIG_OCTEON_PA220=1、CONFIG_OCTEON_PCI_HOST=0、CONFIG_OCTEON_CN70XX=1、CONFIG_BOARDDIR=board/octeon/pa220。
- RAM 环境：autoload=n、ethact=octrgmii0、ethprime=octrgmii0。
- 未定义变量：disable_networking、ipaddr、serverip、gatewayip、netmask、dnsip、bootfile。

当前仍缺：
- 最终构建产物/日志中 CONFIG_CMD_NET、CONFIG_CMD_DHCP、CONFIG_CMD_PING、CONFIG_SYS_DIRECT_FLASH_TFTP 等实际编译值的证据；板级头文件宏不能替代最终配置证据。
- Ethernet 启动枚举/注册日志或该版本确实支持的只读设备列表。ethact 的环境值不能单独证明设备注册成功，也不能证明物理 link-up。

当前工作检查点：`reports/P4-CONTINUATION-2026-11-19.md`。

安全边界继续有效：禁止 saveenv 和任何持久化写入；禁止 tftpboot/tftpsrv/tftpput；TFTP 接收/上传保持 BLOCKED。除非发现阻断性问题并获得用户明确同意，不重新构建镜像。

注：本计划原第 3 节的 TFTP 安全审计/validator 内容仍是独立安全门，不因当前 P4-1 至 P4-5 编号调整而解除；未完成 validator 前不得开放任何 TFTP 接收路径。


## 10. P4/P6 共用 RAM 写入前 validator 当前状态（2026-11-23）

本节覆盖此前 P4 工作分解中的历史下一步描述；不代表 P4 已完成。

### 已知状态

- P5-2C 已完成 PA-220 RAM 启动后的实机 HTTP/TCP 验收，但这只证明固定静态地址下的 Web 服务，不证明 DHCP Client/Ping 功能通过。
- DHCP Client、Ping 成功/超时/超时后接口恢复：仍未完成本阶段实机验收。
- TFTP GET/Server 的接收路径仍然 BLOCKED；不得执行接收测试。
- 2026-11-24：生产 octeon_load_range_check(uint64_t addr, uint64_t len) 已加入集成树；Host Harness 对生产源码执行 32 个场景、121 assertions，0 failures（普通 GCC 与 ASan/UBSan 均通过）。OCTEON N32 对象编译及完整 U-Boot 链接仍待专用 Actions 验证。

### 下一工作项

在重新开放任何 TFTP/HTTP 文件接收或 ELF segment 写入之前，先实现并验证统一 validator：

1. 唯一权威边界来自运行时 `cvmx_bootmem_find_named_block("__tmp_load")` descriptor；不得仅依赖 `loadaddr`、历史 globals 或固定地址。
2. 处理 descriptor 缺失/变化、cached/uncached/physical alias、checked add、零长度、整数溢出、回绕和半开区间边界。
3. 证明允许写入范围不覆盖 U-Boot image、relocation、stack、GD、malloc、exception/bootmap/FDT 等保留区。
4. 在 Host Harness 中覆盖允许与拒绝路径，再使用 Cavium GCC 4.7.0 / OCTEON SDK 5.1.0 完成目标对象编译、完整链接和 map/symbol 检查。
5. 设备重新上电后只进行必要的只读 descriptor 核对；不得为了本工作项刷写镜像或执行任何持久化写入。

当前只有 validator 本体及 Host Harness；尚未把检查调用接入 TFTP store_block()、HTTP payload/chunk 或 ELF64 PT_LOAD/section 写入点。因此这些写入路径继续 BLOCKED，不得执行接收或加载测试。Host PASS 不等于目标端 PASS；待 OCTEON 对象、N32 relocatable link、完整 U-Boot final link 和符号/map 检查完成后，再单独评估最小调用点接入。

### P4 其他遗留项

DHCP-only 测试必须在确认 `autoload=n` 后进行；Ping 成功、超时和超时后 Ethernet 接口恢复仍需单独验证。不得因 P5-2C HTTP 通过而关闭这些遗留项。P4 的实际完成状态必须分别记录，不得以 validator 编译通过替代 DHCP/Ping 实机验证。


## 11. P4-2 统一 RAM validator 实施记录（2026-11-24）

### 已完成的生产实现

- 新增 u-boot/arch/mips/cpu/octeon/octeon_load_range.c 与公开头文件 octeon_load_range.h。
- 每次调用查询运行时 cvmx_bootmem_find_named_block(OCTEON_BOOTLOADER_LOAD_MEM_NAME)；立即复制 static descriptor 的 base/size/name，并连续查询两次比较快照。
- descriptor 必须存在、名称正确、base/size 有效且 base+size 不溢出；load_reserved_addr/load_reserved_size 仅作一致性检查。
- __uboot_code_data descriptor 必须与 gd->bd->bi_uboot_ram_addr/bi_uboot_ram_used_size 一致；该 reservation 覆盖 U-Boot code/data、malloc、stack、bd、gd 和 boot parameters。
- 对低 1 MiB、__tmp_reserved_linux、__tmp_uboot_exception、__fdt、__bootloader_env、__low_reserved、__mac_meminfo、idle-core-loop 执行保留区重叠检查。
- 支持 32-bit identity/physical、KSEG0/KSEG1 和 XKPHYS CCA alias 规范化；拒绝不支持的地址域、KSEG 跨段、XKPHYS MBZ 非零。
- 使用 checked-add 与减法式半开区间验证；零长度、越界、回绕和溢出全部拒绝。

### Host 结果

tests/pa220/ram-range/run.sh 编译生产 validator C 文件本身。结果：32 scenarios、121 assertions、0 failures；普通 GCC 和 ASan/UBSan 均通过。所有拒绝场景均通过 guarded-write 检查，目标缓冲区未改变。

### 仍未完成

- OCTEON SDK 5.1.0 / GCC 4.7.0 目标对象编译和 ABI 检查待 Actions。
- N32 relocatable link、完整 PA-220 U-Boot final link、ELF/map/System.map 检查待 Actions。
- TFTP、HTTP、ELF 写入调用点尚未接入，全部保持 BLOCKED。
- 尚未进行 PA-220 运行时 descriptor 核对；设备保持断电。
- DHCP/Ping 实机验证仍未完成。

descriptor API 的静态实现返回函数内部 static、非 re-entrant 快照；底层查找锁在复制 static 快照字段之前已释放。当前实现立即复制并双读比较，依赖 U-Boot 前台单核命令模型及其他核心停留在 idle loop、没有并发 bootmem writer 的源码约束。若以后引入异步/多核 bootmem 写入，必须重新设计为锁保护的原子快照接口，不能沿用该假设。


## 12. P4-2 验证状态更正与 P6 入口（2026-11-24）

本节覆盖第 10、11 节中有关 validator 尚未完成、TFTP 调用点尚未接入、目标构建待验证的旧状态。

### 已完成

- `octeon_load_range_check()` 生产代码 Host Harness：42 scenarios / 161 assertions / 0 failures；GCC 与 ASan/UBSan 均通过。
- TFTP DATA `store_block()` guard 已由 `scripts/generate-pa220-load-range-makefile-patch.py` 接入固定 PA-220 源码的临时构建树。该路径先做 checked arithmetic / target-width 检查，再在 RAM memcpy 前调用 validator；拒绝时设置 `NETLOOP_FAIL` 并不复制。
- TFTP guard Host Harness：14 scenarios / 64 assertions / 0 failures；GCC 与 ASan/UBSan 均通过。测试使用生成器的同一 `STORE_BLOCK` 函数文本、mock validator 和 intercepted memcpy。
- Actions #45374041373 已验证 OCTEON validator object、N32 relocatable link、完整 U-Boot final link；修改后的 `tftp.c` 编译为 `tftp.o` 并进入 `libnet.o`。

### 仍然 BLOCKED / NOT RUN

- TFTP GET、TFTP Server/WRQ 实际网络接收，以及任何实际 DATA RAM 写入均未测试。
- HTTP 仍为只读；没有 HTTP upload/chunk writer。
- ELF64 PT_LOAD / section fallback 写入仍未接入 validator。
- 尚未重新上电读取 PA-220 的运行时 `__tmp_load` descriptor；设备保持断电。
- DHCP Client、Ping 成功/超时/接口恢复的实机验证仍未完成。

### P6 入口约束

P4-2 的 validator 和 TFTP guard Host/目标编译门已通过，但不代表允许立即运行真实接收。P6 应先完成 RAM-only 接收设计、单一路径选择、容量/校验/失败清理定义；在任何实际传输之前，必须先对设备做只读启动和 descriptor/reserved-block 核对。禁止 saveenv 和所有持久化存储写入。详细证据见 `reports/pa220/P4-2/IMPLEMENTATION.md`。

## 13. Fixed-source TFTP path inventory (2026-11-24)

- `u-boot/net/tftp.c` is the only TFTP protocol implementation. OCTEON `cmd_octeon_tftp.c` is only a command alias to `do_tftpb`.
- The only receive-side RAM `memcpy` is in `store_block()`. TFTP GET/RRQ and TFTP Server/WRQ DATA share one `TFTP_DATA` handler and one `store_block()` call; multicast receive shares it too.
- Both block-wrap update call sites are guarded against arithmetic failure.
- TFTP PUT's `load_block()` reads from local `save_addr` into outbound packet data; it does not write received bytes into RAM. Source-read range/confidentiality is a separate risk and is not covered by this receive validator.
- Optional `CONFIG_SYS_DIRECT_FLASH_TFTP` retains a `flash_write()` branch in `store_block()`. The CN70XX validator runs before the RAM/flash branch and rejects non-RAM destinations; the flash configuration/path is not runtime-tested and must remain unused.

See `reports/pa220/P4-2/IMPLEMENTATION.md` for the generated patch hash and Host/target evidence.


## 12. P4-6：MGT DHCP Server 与上游 DHCP 隔离（2026-11-29 新增）

目标：PA-220 在专用 MGT 维护接口上为直连维护电脑自动分配 IPv4 地址，使串口/TFTP/Web 维护不必依赖用户手工给 PC 配置静态地址。此项是新增设计/实现任务，尚未实现或验收。

### 已有源码证据与不能直接移植的部分

- 固定 uBootKit 审计报告 `audit/P1-A3-BOOTP-DHCP.md` 已确认其 DHCP Server 在 `dhcpd.c`，通过全局 UDP handler 与网络主循环处理 DHCPDISCOVER/REQUEST；它不调用 `saveenv()`。
- 该 uBootKit 实现存在必须修复的缺陷：8 个 lease 槽与 101 地址池不匹配、租约没有内部过期回收、池耗尽可能重复分配、不同 netmask 的默认池回退可能不在当前子网、缺少 DECLINE/RELEASE 处理。不得原样移植。
- 固定 PA-220 源码 `sdzbzyh/pa220-openwrt@801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8` 已有旧 NetLoop UDP 收包/发送能力：`NetReceive()` 把 UDP payload 交给当前 `udp_packet_handler`；`net_get_udp_handler()` / `net_set_udp_handler()` 管理 handler；`NetSendUDPPacket()` 使用 `NetTxPacket` 发送 UDP。
- 当前集成树的 TCP IPv4 emitter 使用独立的静态 `tcp_ipv4_tx_frame`，不使用 `NetTxPacket`；`pa220 web` 前台循环持续调用 `eth_rx()`，因此 DHCP UDP 与 HTTP TCP 共用单一收包循环在架构上可行，但必须通过 Host/目标测试证明 handler 生命周期和报文缓冲互不干扰。
- PA-220 专用管理口初始化路径在静态审计中注册为 `octmgmt0`；`octrgmii0` 是另一条 AGL/SGMII 接口路径。DHCP Server 不得默认绑定当前任意 Ethernet 设备。

### 实施约束

1. DHCP Server 默认关闭；仅由显式的维护服务参数启用，例如 `pa220 web dhcpd`。普通 `pa220 web` 不启动 DHCP Server。
2. 启动时必须确认当前接口是经实机确认的专用 MGT 设备（预期名称 `octmgmt0`）；设备缺失或名称不符时 fail closed，不回退到 `octrgmii0` 或其它接口。
3. DHCP Server 与 DHCP Client 不并行运行；不创建第二个 NetLoop，也不覆盖 TCP handler。DHCP handler 只处理 UDP dst 67 / src 68、BOOTP REQUEST、Ethernet htype/hlen、有效 magic cookie 和受支持的 DHCP message type。其它 UDP 报文交还原 handler（若存在）。
4. DHCP 服务不得使用全局 `NetSetTimeout()` 与 TCP/其它协议争用唯一 timeout handler；租约到期由现有前台主循环按 wrap-safe timer 轮询。
5. 采用小型一致的地址池与租约槽（首版最多 8 个客户端），每个地址最多一个活动 lease；内部记录到期时间，支持续租和 RELEASE/DECLINE 回收；池耗尽必须拒绝，绝不回退到池首地址。
6. 地址池必须从明确的 server IP/netmask 推导，拒绝非连续掩码、网络/广播地址、server 自身地址、组播/环回/零地址、池范围溢出和与 server 子网不匹配的配置。不得无条件沿用 uBootKit 的 192.168.1.100–200 回退池。
7. 初步候选默认网络为 MGT `192.168.1.1/24`，首版候选池 `192.168.1.100–192.168.1.107`，lease 3600 秒；该默认值须先在 PA-220 实机确认 MGT link/接口映射后才可固化。DHCP option 不通告不存在的 gateway、DNS、PXE 或 bootfile 服务。
8. 所有配置只存在 RAM；不调用 `saveenv`，不写 SPI/eMMC/NAND/EEPROM/CPLD。
9. “上游 DHCP 隔离”必须区分设备自身与二层网络：服务端 handler 应忽略上游 OFFER/ACK（它们不是发往 server UDP 67 的 BOOTREQUEST）；但 U-Boot 无法阻止共享交换机把其它 DHCP Server 的广播 OFFER 直接送达 PC。最终维护场景必须使用 PC 与 MGT 口直连，或由外部 VLAN/隔离交换机提供二层隔离。不得声称仅靠 U-Boot DHCP handler 就能过滤外部交换机上的上游服务器。
10. DHCP Server 只在用户显式启用后启动；Web UI 不提供任意网络参数写入或保存配置的按钮。

### 先 Host、后目标、再实机的验收顺序

- Host fixture：DHCPDISCOVER/OFFER、REQUEST/ACK、错误 server-id/请求地址/子网、NAK、RELEASE/DECLINE、续租、租约到期、地址池耗尽、重复 MAC、不同 MAC 冲突、畸形 option 长度/缺失 END/重复 option、非 BOOTREQUEST、relay giaddr、非 DHCP UDP 包链式处理、计时器回绕。
- 固定 Cavium SDK 5.1.0 下 DHCP module object、N32 relocatable link、完整 U-Boot final link。
- 设备只读确认 `octmgmt0` 注册和 link；再通过 RAM-loaded U-Boot 启动显式 DHCPD 服务，用 PC 直连 MGT 验证自动获得地址、续租和退出恢复。
- 不连接上级 DHCP 网络进行首次实机验证；不执行原厂 PAN-OS 启动。

### 当前状态

**HOST CORE IMPLEMENTED / TARGET VALIDATION IN PROGRESS / NETWORK INTEGRATION NOT STARTED.** 独立 lease/parser core 与 Host fixture 已提交；Actions Host suite 60 assertions / 0 failures。下一步完成 pinned Cavium N32 object audit，再接入 `pa220 web` 单一事件循环；不得复制 uBootKit `dhcpd.c` 的有缺陷租约分配器。


## 14. P4-6 DHCP Server core review — continuation checkpoint (2026-11-29)

The existing pure packet/lease core and Host fixture were reviewed before integration; no repeated Host test run is claimed in this checkpoint.

**Core behaviors confirmed by source review:**
- Config validation requires a contiguous /1–/30 mask, server/pool in one subnet, excludes network/broadcast and server address from pool, lease 1–86400 s, and pool size ≤8.
- Packet processing bounds packet length (240–576), reply capacity (≥264), UDP ports (68→67), BOOTP request fields, Ethernet chaddr unicast, DHCP cookie and option parsing; unknown options are skipped, duplicate recognized options/malformed lengths/end marker are rejected.
- Lease state is bounded to 8 records; expiry uses wrap-safe signed timer comparison; OFFER allocation, ACK conflict checks, RELEASE and DECLINE are represented in core.
- No dynamic allocation is used by the pure core.

**Integration gates before enabling service:**
1. Target workflow must pass for the exact branch head: fixed source checkout, GCC 4.7/N32 object ELF, undefined-symbol and stack-usage audit. This review does not infer that the workflow ran or passed.
2. The packet core is not a network service yet: no socket/UDP adapter, MGT-only interface binding, service lifecycle, or event-loop integration is evidenced by these two files. DHCP must remain disabled until those layers and isolation checks are complete.
3. Review integration semantics for DHCP REQUEST server-id handling (SELECTING vs INIT-REBOOT vs RENEWING) before live test. Current core permits some requests without server-id and applies one broad request path; adapter/phase-aware validation should be explicit and covered by Host fixtures.
4. Real-device test must use the dedicated MGT port directly connected to an isolated host with no upstream DHCP; test remains sequential with Web/TCP services and RAM-only settings, no `saveenv`.

Status: core review recorded; target object/N32 link/full U-Boot link and adapter integration remain unverified/pending.


### 2026-11-29 target validation gate tightened

Workflow `.github/workflows/pa220-p4-6-dhcpd.yml` now additionally audits the N32 relocatable-link result: captures undefined symbols, rejects dynamic allocation references, and archives linked size. Change committed as `b3edfc3ae3c78ac109a852f08f13dca9c2967a3d`. This commit modifies a workflow path and should trigger Host + target jobs on the integration branch. Connector status/run listing currently returned no runs/status for this commit, so execution is **trigger expected / result not verified**, not PASS.


## 14. P4-6 实机 DORA/Web 成功与 P4-7 自动启动（2026-11-29）

### P4-6 显式启动服务实机证据补充

用户提供的抓包和串口结果确认：
- MGT 物理接口为 `octrgmii0`，MAC `08:30:6b:e1:be:08`。
- DORA 顺序：frame 2 Discover（PC MAC `3c:97:0e:d4:e1:0e` -> broadcast）；frame 3 Offer（PA-220 `192.168.1.1` -> broadcast，yiaddr `192.168.1.100`）；frame 4 Request；frame 5 ACK（yiaddr `192.168.1.100`）。
- PC 成功获得 `192.168.1.100` 租约，浏览器可打开 PA-220 Web 页面。
- 服务由显式命令启动，Ctrl-C 后输出 foreground service stopped by user。此结果证明当前显式 DHCP+HTTP 路径实机成功；不证明默认启动时自动运行。
- 用户要求最终版本正常进入 U-Boot 后自动启动 DHCP Server，电脑连接 MGT 并设置自动获取地址即可使用。默认网段优先采用 `192.168.1.0/24`，服务器 `192.168.1.1`，池 `.100-.107`，仍需保留有效配置/子网校验。

### P4-7：自动维护服务与串口 CLI 协作

**状态：需求已确认；实现未开始。** 这是当前唯一优先工作单元，不得跳到 P11。

目标：U-Boot 正常进入命令行时，MGT DHCP Server 自动就绪；维护电脑无需串口启动命令即可获得地址。HTTP/Web 同时可访问，串口 CLI 仍然可交互。

设计要求：
1. 不得直接在 `preboot`/默认启动命令中调用当前阻塞式 `pa220 web dhcpd`；它会占用命令行，不能作为后台服务方案。
2. 审计固定 PA-220 源码中的 `main_loop`、readline/console polling、`tstc/getc`、`eth_rx` 和 NetLoop 生命周期，找出单一、无重入的协作式轮询入口。
3. 维护服务轮询至少处理 MGT Ethernet RX、DHCP UDP、HTTP TCP 状态机/超时、租约过期和 watchdog；串口输入必须及时回到原生 CLI parser。网络无流量时不能忙等耗尽 CPU。
4. 自动启动只初始化 RAM 状态和 MGT 接口；不调用 `saveenv`，不写 SPI/eMMC/NAND/EEPROM/CPLD。若 MGT 注册/初始化失败，打印明确错误并回退正常 CLI，不影响串口命令。
5. 维护服务与 DHCP Client/Ping/TFTP 等其他 NetLoop 命令之间必须有明确互斥/暂停规则，避免多个模块同时拥有 UDP handler 或 Ethernet RX。
6. 提供可观察的状态及显式停止/恢复入口；服务停止后串口 CLI 不失效，恢复服务不得重复注册 handler 或泄漏状态。
7. DHCP 默认地址/池从经过校验的服务地址和掩码推导；默认候选为 `192.168.1.1/24` 与 `.100-.107`。保留用户显式配置的可选覆盖能力，但不将历史 TFTP 主机网段 `192.168.2.0/24` 固定为产品默认值。

验证顺序：
- Host Harness：自动启动成功/失败回退、console 输入与网络 poll 交替、DORA、HTTP、lease expiry、服务停止/恢复、handler 生命周期、NetLoop 命令互斥、重复初始化/清理。
- OCTEON SDK 5.1.0 / GCC 4.7.0：目标对象、N32 relocatable link、完整 U-Boot final link、map/stack/符号审计。
- RAM-only 实机：冷启动进入 U-Boot 后无需命令即捕获 DORA；PC 获得 `192.168.1.100-107`；HTTP 页面可用；同时可通过串口执行 `pa220 status` 等命令；PC 断开/重连可重新获取租约；关闭/恢复服务后无残留 handler/环境变化。
- 每轮实机结束后断电；不启动 PAN-OS，不调用 `saveenv`，不写任何持久化介质。

P4-7 通过后，再关闭 P4 其余独立遗留（DHCP Client/Ping 的成功、超时与接口恢复证据；TFTP PUT 源范围审计等），然后完成 P5-3 浏览器布局验收。P11 只在 P4/P5/P6/P7 适用功能逐项有明确状态、P8/P9/P10 风险边界和用户授权状态均列明后执行，不是替代这些开发阶段的捷径。


## 15. P4-7 固定源码 CLI/维护服务调度审计（2026-11-29）

固定 PA-220 源码 `801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8` 的第一轮调度审计已完成：

- `include/configs/octeon_pa220.h` 启用 `CONFIG_SYS_HUSH_PARSER`；Hush 的 U-Boot 输入路径 `get_user_input()` 调用全局 `readline()`。
- `common/main.c` 的 `main_loop()` 在进入 Hush parser 前调用弱符号 `board_enter_cli()`。PA-220 可在板级覆盖该 hook，作为一次性自动维护服务启动入口；服务初始化失败时 hook 必须返回，让原生 CLI 正常启动。
- `common/main.c` 的 `readline_into_buffer()` 在启用 `CONFIG_CMDLINE_EDITING` 时调用同文件的 `cread_line()`；编辑路径和非编辑路径最终都会阻塞等待 `getc()`。目前无持续的 Ethernet RX poll，因此只在 `board_enter_cli()` 启动 DHCP 并不能形成后台服务。
- 候选协作式入口是在两个 readline 输入路径的串口等待循环中，以 `tstc()` 检查串口输入；串口暂时无字符时调用 `pa220_maintenance_poll()`（一次 `eth_rx()`、DHCP lease expiry、HTTP/TCP poll、watchdog），再短暂 delay，直到串口字符到达。**单次 `eth_rx()` 的耗时上界尚未证明**；固定驱动使用等待式 work request，空闲时还会检查链路，不能仅凭调用一次就称为有界。相关设备队列、时延和所有权问题解决并验证后才可接入，而不是使用阻塞式前台命令。
- `common/command.c` 的 `cmd_process()` 通过唯一 `cmd_call()` 调用实际命令函数；源码注释明确这是 U-Boot 唯一命令调用路径。可在该层引入 board/service begin/end hook，以在命令执行期间暂停后台 MGT service，避免它与 DHCP Client、Ping、TFTP、其他 NetLoop 命令竞争全局 Ethernet/UDP handler；命令返回后再恢复服务。需要嵌套深度保护，确保 hush/run_command 的嵌套命令不会重复 halt/init 或错误恢复。
- 不应在 `getc()` 中直接执行完整网络 poll，因为底层 serial getc 可能阻塞；也不应仅用 `preboot=pa220 web dhcpd`，因为当前命令是无限前台循环，会占住 CLI。

### 下一步实现拆分

1. 在板级维护服务模块中增加一次性启动、poll、pause/resume、stop/status 状态机；默认使用经过校验的 `192.168.1.1/24` 与 `.100-.107`，绑定真实 MGT `octrgmii0`。
2. 通过 `board_enter_cli()` 自动启动服务；注册维护轮询 hook；初始化失败时回退 CLI。
3. 在两个 readline 等待分支加入串口空闲时的 poll/delay；保证 serial 输入优先，避免忙等。
4. 在中央 `cmd_call()` 周围增加可嵌套的服务暂停/恢复 hook；确认网络命令可独占 NetLoop，命令退出后恢复自动维护。
5. 为上述状态机和调度器建立 Host Harness，覆盖启动/失败回退、空闲轮询、串口输入优先、命令嵌套、网络命令互斥、命令返回恢复、停止/重启、重复初始化与错误清理。
6. 固定源码补丁必须由生成器从精确源码差异生成，diff 由 `git diff --binary` 产生；独立 Actions 完成 Host、Cavium object、N32 link、完整 U-Boot final link 与 map/stack audit。

审计范围只覆盖固定源码控制流，不代表上述实现已经写入。**当前状态：调度入口已定位；P4-7 生产实现、Host/目标构建和自动启动实机验收仍 NOT DONE。**


## 16. P4-7 fixed-source path correction (2026-11-29)

During implementation preparation, the fixed PA-220 source tree was checked directly at `801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8`. The earlier section 15 named `common/cli_readline.c`; that path does **not** exist in this source snapshot. This is corrected here before generating any production patch.

- Both interactive serial input paths are implemented in `u-boot/common/main.c`, not `common/cli_readline.c`: `cread_line()` has the `while (!tstc())` wait loops around lines 789/798, and `readline_into_buffer()` has the corresponding wait loops around lines 1067/1076. The poll hook must be inserted only in the idle/no-serial-input portions, with serial input priority and watchdog servicing preserved.
- `u-boot/common/main.c` already defines weak `board_enter_cli()` and calls it once after `process_boot_delay()` before entering Hush. `u-boot/board/octeon/pa220/pa220_board.c` supplies a strong implementation that turns on the PA-220 ALM green CLI indicator (CPLD reg7 bit2). P4-7 must extend this existing board function and preserve its CPLD behavior; it must not add a second conflicting definition.
- `u-boot/common/command.c` has the central `cmd_call()` around the actual command function call. The begin/end maintenance pause hooks belong around that call, with a nesting counter and guaranteed resume after command return. Hook failure must not suppress the original command.
- `u-boot/net/net.c` owns global `udp_packet_handler`, `NetSetTimeout()` and the legacy `NetLoop()` lifecycle. Background maintenance must save/restore the prior UDP and timeout handlers and must never run `NetLoop()` recursively or call `eth_rx()` while a NetLoop-based command owns the network stack.

No source code was changed by this correction. The previous section 15's path reference is superseded by this exact-source correction. Production implementation and all Host/target/device gates remain NOT DONE.
