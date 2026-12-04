> **历史文档（最后更新 2026-11-30）。** 其中的状态、分支名和“不得 / 必须 / 禁止”只对当时的阶段有效，不是现行规则。现行规则见根目录 AGENTS.md，当前任务见 reports/pa220/K8/ 下最新的 RESUME 接续文档。

# P4-7 工作记录：需求梳理与前台轮询拆分

## 状态（2026-11-29）

P4-7 自动 DHCP/HTTP 与 CLI 协作 **尚未完整实现、未作目标构建、未实机验收**。前台命令已提取内部 start/poll/stop，但不是可公开使用的后台 API，不能在尚未解决网络所有权时从 CLI 调用。本文件下方首轮记录保留审计历史，第二轮更新见末节。

## 本轮源码复核

从 GitHub 按固定版本 `sdzbzyh/pa220-openwrt@801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8` 读取 `u-boot/common/main.c`、`common/command.c`、`net/net.c`、`board/octeon/pa220/pa220_board.c`；本仓库的 Web 源码与已集成的 TCP patch 另行对照。以下是静态审计发现，不是新设备行为证明：

1. `main_loop()` 在 `process_boot_delay()` 之后、进入 Hush 之前调用 `board_enter_cli()`；只有进入 CLI 的路径才能到达。已有强定义先检查 CPLD boot-bus，条件不符时直接 return；扩展时不能把启动服务无意放到该早退之后，也不能改变现有 LED 位的语义。
2. 两种 readline 路径确实都在 `common/main.c`，但已有 `while (!tstc())` 分别受 `CONFIG_BOOT_RETRY_TIME`、首字符 timeout 或 `CONFIG_SHOW_ACTIVITY` 控制；不能只在这些现有条件循环内插入 poll，否则普通无 timeout 路径仍直接阻塞于 `getc()`。需要为适用配置设计统一的非阻塞等待，并保留超时、活动指示、watchdog 和串口输入优先语义。
3. `cmd_call()` 是 `cmd_process()` 中调用命令函数的入口，但这本身不足以证明暂停/恢复安全：嵌套命令、前台 Web、状态/停止/恢复命令、命令内交互或不返回的启动命令均需单独定义与测试；暂停不能吞掉命令结果或覆盖命令对环境的合法 RAM 修改。
4. 固定 `net.c` 的 `net_init()` 首次调用会清理 UDP、ARP 和 timeout handler，`NetLoop()` 负责 Ethernet 生命周期，并在多条退出路径清理 handler。`net_get_udp_handler()`/`net_get_arp_handler()` 存在，但该固定文件中的 `timeHandler`、`timeStart`、`timeDelta` 为静态状态，现有 `NetSetTimeout()` 不是完整的 timeout 状态读取/恢复 API；不能声称简单保存 UDP 指针即可保存所有网络状态。集成 TCP patch 提供 setter，也需核实所有权与清理；不要在有其他网络所有者时盲目清空 handler。
5. 单次调用 `eth_rx()` 不等于已证明收包耗时有上界；需检查 MGT 驱动和异常/大量流量下的行为，再决定延迟和串口响应保证。中断 CLI 命令期间如何处理当前 HTTP 连接和 DHCP 租约也需明确；不能把暂停后自动重启误判为保持连接或保留租约。

## 本轮变更与验证

- 生产代码：抽取前台单轮操作，保持顺序为 watchdog、`eth_rx`、HTTP 服务、DHCP 租约过期、TCP poll、HTTP 服务；原命令继续独占该生命周期。
- Host fixture：增加每次 RX poll 都重置 watchdog 的检查，并在 Ctrl-C 已待处理时再次启动/停止，确认不发生 poll 且清理与重复启动正常。该 fixture 的 Ethernet/环境为 mock，不能替代 DHCP 网络所有权或实机验证。
- 本轮 Host：`bash tests/host/http_lifecycle/run.sh`；`bash tests/host/pa220_dhcpd_core/run.sh`；`bash tests/host/pa220_dhcpd_adapter/run.sh`；`sh tests/host/pa220-command-dispatch/run.sh`。HTTP 29 scenarios / 161 checks、DHCP core 71 assertions、adapter 22 assertions（含 sanitizer 执行）均无失败；前台真实 TCP/HTTP 模拟和命令分发 generator 通过。
- 本轮未运行 Cavium 目标编译或完整构建，未生成新可验收镜像，未进行设备操作。历史目标构建结果仅适用于对应历史提交和产物。

## 下一工作切片

先设计并实现可单独 Host 测试的生命周期与网络所有权协议，明确资源获取顺序、部分启动失败逆序回滚、重复 stop、暂停/恢复与已停止状态、环境变量变更冲突、UDP/TCP/ARP/timeout 的互斥方式和 handler 清理；明确命令分发嵌套与停止命令语义。验证后再对固定源码生成补丁，接入完整的 readline 非阻塞等待与现有 board hook。必须先有对应自动化 Host 测试，再按 [P4-7 计划](../../../doc/pa220/P4-PLAN.md) 运行固定工具链目标门和 RAM-only 设备门；在这些门通过前不声称自动服务可用。

## 后续增量：前台生命周期拆分（2026-11-29）

- 将前台服务拆成内部 `pa220_web_start()` / `pa220_web_poll_once()` / `pa220_web_stop()`；仍只从 `pa220 web` 前台路径调用，未加入 CLI 空闲轮询、自动启动、暂停/恢复或公开状态命令。
- 记录已获取资源，避免启动失败时清除本服务从未注册的 TCP handler；重复 stop 不再重复操作网络或环境。长环境值在任何环境写入之前拒绝，避免以前的截断快照导致错误恢复。恢复不存在的变量时避免对已不存在的键再次删除造成虚假警告。前台 cleanup 的真实 `setenv` 失败仍只打印警告，尚不能作为后台服务可靠恢复机制。
- 新增 `tests/host/http_lifecycle/test_service_lifecycle.c`，在 mock 边界下直接调用生产静态函数：未注册 MGT、过长快照、三个环境写入点分别失败、无效 MAC、Ethernet 初始化失败、重复 start、一次 poll、stop/重复 stop、已有/不存在环境值恢复，以及恢复失败后其他清理继续执行；测试启动失败时不清除 fixture 中已有的 TCP/UDP handler。正常 Host 与 ASan/UBSan 均为 **44 checks / 0 failures**；执行 `bash tests/host/http_lifecycle/run.sh` 和 `bash tests/host/http_lifecycle/run-service-sanitized.sh`。原前台 HTTP 完整模拟通过，HTTP 29 scenarios / 161 checks、DHCP core 71、adapter 22、dispatcher generator 通过。
- 这些 fixture 使用模拟 `net_init()`、environment 和 Ethernet，**没有证明**真实固定源码的 `net_init()` 首次清理全局 handler、timeout 或真实网络收发的互斥。启动成功路径仍覆盖 TCP handler；其所有权、命令期间环境修改、恢复失败处理、timer 语义和 pause/resume 必须在后台集成前解决。
- 初次查询目标工具链仓库 `sdzbzyh/pa220-toolchains` 的 GitHub API 返回 HTTP 403 `Resource not accessible by integration`。后续重试已成功：仓库可读且为 public，release `octeon-sdk-5.1.0` 的 SDK 压缩包与 SHA-256 文件均可列出；此前权限阻塞已不再存在。
- 随后的 SDK 下载重定向到 `release-assets.githubusercontent.com` 时返回 EOF，具体原因未确认；未取得 SDK，未进行 SHA-256 核验，也未运行目标构建。已有 workflow 用 Actions 下载并校验同一 release，可考虑在获准发布当前工作到本会话分支后使用适配该分支的 Actions；不接受未经验证的替代工具链。
- 没有设备操作，也没有声称新 P4-7 镜像或自动服务验收通过。

## 后续增量：MGT 初始化与环境恢复加固（2026-11-29）

### 固定源码发现

只读审查固定源码 `801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8` 的 `u-boot/net/eth.c`：`eth_init()` 在设备初始化失败时通过 `eth_try_another()` 轮换注册网卡；该函数仅在 volatile 环境变量 `ethrotate=no` 时禁止轮换。`eth_init()` 还可能根据环境同步设备 MAC。原前台服务只在 `eth_init()` 之前检查 MGT 与 MAC，不足以证明初始化后仍在物理 MGT。`eth_set_current()` 可在当前 `ethact` 缺失或无对应设备时通过 `eth_current_changed()` 写入/规范化该变量。源码路径：[net/eth.c](https://github.com/sdzbzyh/pa220-openwrt/blob/801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8/u-boot/net/eth.c)。

### 本轮实现

- DHCP 前台服务启动前在 RAM 中快照 `ethrotate`，设置 `no` 后才允许 `eth_init()`；无法安全保存或设置则 fail closed。该设置在 stop 时按原值/原缺失状态恢复，不调用 `saveenv`。初始化之后再次检查设备指针、MGT 名称及 MAC，再刷新网络全局信息，之后才注册 handler。即使下层意外切换，也不会在错误接口注册 DHCP/HTTP handler 或开始 RX；这一防御不证明异常下层从未初始化错误接口。
- 对 `ethrotate`、`ethact`、`ipaddr`、`netmask` 只恢复服务实际尝试修改的值；如果当前值已不等于服务写入值也不等于原值，报冲突并不覆盖。`setenv` 返回失败但已写入服务值时仍尝试回滚；其他字段的清理不会因单项失败而跳过。cleanup 失败/冲突返回失败，前台命令不再报告成功。
- 固定 U-Boot 的 `eth_set_current()` 可能在恢复后重建/规范化 `ethact`；本轮增加恢复后的核对，发现不一致时报告失败，而不是声称精确恢复。**这只是检测，并未解决所有此类恢复问题**。状态和原快照在 stop 后清空，尚无持久的重试/显式确认机制；不能将此实现直接用于后台暂停/恢复。
- 上述变更仍仅用于显式前台服务。未开放自动启动、CLI 空闲轮询、命令互斥或新远程写接口；NetLoop 的 handler/timer 所有权和嵌套问题仍待设计。

### 验证与限制

- `bash tests/host/http_lifecycle/run.sh`：前台 HTTP 模拟、HTTP 29 scenarios / 161 checks、生命周期 **98 checks / 0 failures**；`bash tests/host/http_lifecycle/run-service-sanitized.sh`：生命周期 **98 / 0**（ASan/UBSan）。fixture 覆盖 `ethrotate` 写入失败、已存在/缺失/禁用状态、初始化期间错误设备及其 ethact 更新、无效 MAC、四项环境冲突、setter 失败后已修改、清理错误传播以及模拟 `eth_set_current()` 重建 ethact。
- `bash tests/host/pa220_dhcpd_core/run.sh`：71 assertions / 0；`bash tests/host/pa220_dhcpd_adapter/run.sh`：22 / 0（含 sanitizer）；`sh tests/host/pa220-command-dispatch/run.sh`：PASS。
- Host 的网卡和环境是 mock；没有在 Host 中直接执行固定源码的完整 `eth_init()`/driver 或模拟网络栈所有全局副作用。没有 Cavium 目标编译、完整链接或新镜像实机验证；历史实机结果不能用于本次代码。

## 后续增量：未接入的协作控制层（2026-11-29）

- 新增 `pa220_maintenance` 状态接口和控制层，复用前台 start/stop/poll；构建脚本复制头文件。**目前没有任何生产调用者**，未接入 board hook、readline、命令分发或可见 CLI 命令，因此不改变开机/交互路径，也不构成自动 DHCP/HTTP 功能。
- 定义 OFF、RUNNING、PAUSED、FAILED，串行、非中断上下文调用；命令 begin 成功后必须配对 end，嵌套期间仅在最外层 end 后尝试重启。暂停时 disable 取消重启，enable 延后；暂停会断开连接并丢弃 DHCP 租约，不保证连接或租约连续。begin 失败不增加深度，调用者不得在清理不完整时执行可能使用网络的命令。启动、暂停清理、停止或契约错误进入 FAILED，禁止自动重启或 poll；当前没有生产故障清除/重试接口，不能把这一状态机当作可供用户恢复的成品。
- 控制层自身**不取得或验证网络资源独占权**。TCP 前驱不能完整保存，真实 `net_init()`/ARP/timeout 与 NetLoop 的副作用尚未闭环，环境快照在 stop 失败后丢失且只检测某些冲突；未来集成必须先解决这些问题、故障恢复及命令返回值策略。现有前台服务或其他网络所有者运行时也不能无保护地调用控制层；测试中的拒绝接管并不能替代通用所有权保护。
- `bash tests/host/http_lifecycle/run.sh`：前台模拟 PASS、生命周期及控制层 **156 checks / 0 failures**、HTTP **161 checks / 0 failures / 29 scenarios**；`bash tests/host/http_lifecycle/run-service-sanitized.sh`：**156 / 0**（ASan/UBSan）。另运行 DHCP core **71 / 0**、adapter **22 / 0**（含 sanitizer）、命令分发 generator PASS、`bash -n build-pa220.sh` 和 `git diff --check`。模拟了嵌套、延迟启动、取消恢复、失败锁存、不平衡及溢出等；网络栈、环境与网卡仍是 mock。
- 未执行目标编译、完整链接或设备验收，也未发布、推送、运行 Actions 或执行持久写入。下一步优先建立可验证的真实 handler/timeout/Ethernet 独占与失败恢复机制，之后才评估 CLI 接入及固定目标构建。

## 后续增量：已知回调/ARP 占用检查及 MGT RX 审计（2026-11-29）

### 实现与契约

- 新增 `patches/pa220/0007-pa220-network-idle-observation.patch`，按已有构建脚本的补丁顺序应用于固定上游；在 `net.c` 增加只读 `net_pa220_callbacks_idle()`。它检查 UDP/ARP 是否为未初始化的 NULL 或原生 `dummy_handler`、TCP 是否为 NULL、timeout handler 是否为空、`NetArpWaitPacketIP` 是否为零；若配置 `CONFIG_CMD_TFTPPUT` 还检查 ICMP handler。此函数不重置、不调用、不保存这些状态。
- 实验性控制层在真正启动或外层命令结束后重新启动**之前**检查；发现已知占用即 FAILED，禁止自动恢复且不调用前台 start、环境写入或 `eth_halt`。这避免在明显有其他 callback 或 ARP 等待时让 `net_init()` 首次清理它们。原阻塞式前台命令没有增加该准入检查，现有使用行为不等于后台安全。
- 此检查**不是锁**，不能证明 NetLoop 不在运行、网卡没有其他所有者、回调后续不会改变或硬件队列独占；不会保存或恢复原先的 callback/timeout，也不解决清理失败后的环境快照丢失。调用前、整个运行期间及清理期间仍必须由未来的完整协议保证互斥。该控制层仍无生产调用者，未实现 CLI hook 或自动启动。

### 固定源码补充审计

- 固定上游 `net/net.c` 的 `net_set_udp_handler(NULL)` 和 `net_set_arp_handler(NULL)` 实际设置为 `dummy_handler`，不是 NULL；首次 `net_init()` 在 `net_clear_handlers()` 之前调用 `ArpInit()`，后者清除待发 ARP 状态，因此仅保存 UDP 指针或在 `net_init()` 之后才检查都不足以避免破坏已有状态。
- 固定上游 [`drivers/net/octeon_eth.c`](https://github.com/sdzbzyh/pa220-openwrt/blob/801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8/u-boot/drivers/net/octeon_eth.c) 中 AGL 接口注册为 `octrgmiiN` 并绑定 `octeon_eth_recv`，它调用 `cvmx_pow_work_request_sync(1)`（固定 `cvmx-pow.h` 中 1 为 `CVMX_POW_WAIT`），空队列时还调用 `cvm_oct_configure_rgmii_speed()`，源码注释称部分接口链路检查很慢。每次函数最多处理一个取出的 work，但**这不证明单次耗时上界、CLI 延迟或 watchdog 安全**。
- 同一接收函数读取 work 后直接传给 `NetReceive`，函数内未见按 `dev` 比较 work 的入端口；共享 POW 队列的实际配置、其他接口是否能投递、残留 work 及其端口编码尚未验证。不能据此断言跨接口收包已发生，也不能仅凭当前 `ethact=octrgmii0` 声称 RX 已严格隔离到 MGT。继续审计硬件队列和 port 元数据并设计验证后，才考虑修补接收过滤；本轮没有改变设备驱动。

### 验证

- 基于从 GitHub 读取的固定 `net.c`（SHA-256 `693ec43e294b8e1baff325238d3a8df057e817596451655eb912b5f7c17ecee0`）和 `include/net.h`（`636e21d6686cc619abc1094f8455330e74d15992a18855a6a10ac0a1b116ef9b`），在临时目录依次对两文件应用现有 `0003`、`0005` 和新 `0007`；`0007` 的反向 apply check 通过。这里只检查这两个文件的补丁顺序，不是完整构建。
- `python3 tests/host/pa220-network-idle/run.py`：从新 patch 提取实际判断函数，独立编译运行，未配置/配置 `CONFIG_CMD_TFTPPUT` 分别 **8/0、9/0**；覆盖初始 NULL、dummy、各非空 handler、ARP 等待以及观测不修改状态。它不是完整 `net.c` 或实际 NetLoop 测试。
- `bash tests/host/http_lifecycle/run.sh`：生命周期与控制层 **165/0**、HTTP **161/0 / 29 scenarios**、前台模拟 PASS；ASan/UBSan 生命周期 **165/0**。控制层准入边界是 mock，另覆盖首次启动和命令返回时拒绝及拒绝后无环境写入。DHCP core **71/0**、adapter **22/0**、dispatch PASS；`git diff --check` 和 `bash -n build-pa220.sh` PASS。
- 未进行 OCTEON 目标编译、完整链接、设备测试、发布或持久写入。

## 后续增量：早期失败清理与 ethact 冲突（2026-11-29）

### 问题与修改

- 复查发现：服务在尝试设置四个 RAM 环境变量期间失败时，原清理路径仍无条件调用 `eth_set_current()` 和 `net_init()`。若这是系统首次 `net_init()`，它会初始化 ARP 并清除已有回调，即使服务从未到达网络初始化阶段。这是前台路径也存在的具体清理缺陷，不是完整后台互斥问题的解决方案。
- 在生命周期记录中分别标记是否曾进入接口选择和 `net_init()`。清理只对已进入的阶段进行对应同步；四个设置点在选择接口前失败时，只回滚实际尝试的环境修改，不凭空触发接口选择或首次网络初始化。模拟首次 `net_init()` 清除 TCP/UDP 的新回归在修复前失败，修复后通过；失败 setter 是否已经改变值都覆盖。
- 另发现：恢复 `ethact` 检测到外部冲突并声称不覆盖后，原代码仍会调用 `eth_set_current()`；固定源码对不匹配任何注册设备的 `ethact` 会调用 `eth_current_changed()` 重新写成当前设备名，间接覆盖了冲突值。现在在恢复失败/冲突时不重选接口；服务原本没有修改 `ethact` 但它在运行中被外部更改时，同样不调用可能规范化它的函数，并返回失败。对恢复失败仍不保留快照、不提供重试，仍不能接后台。
- 这些修改不代表普通服务成功后首次 `net_init()` 能保留既有回调：后台实验性控制层仅在已知 callback/ARP 空闲时准入，普通前台路径未加该检查；网络与 Ethernet 完整独占仍未实现。按值比较仍不能区分 ABA 或外部写入同值；`eth_set_current()` 在原始 `ethact` 不存在或无效时仍可能重建/规范化，已有检查会报错，但没有无损恢复保证。

### MGT 接收源码进一步核对

- 固定 [`cvmx-wqe.h`](https://github.com/sdzbzyh/pa220-openwrt/blob/801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8/u-boot/arch/mips/include/asm/arch-octeon/cvmx-wqe.h) 的 `cvmx_wqe_get_port()` 说明返回规范化 IPD ingress port；驱动 `octeon_eth_initialize_ports()` 使用 `cvmx_helper_get_ipd_port(interface, 0)` 等值初始化设备 `priv->port`。这为后续源端口核对提供候选，但仍须验证 CN70xx/AGL 的实际编码、工作队列配置和其他 work 类型，不能现在直接以丢包实现宣称隔离。
- 固定 [`cvmx-pow.h`](https://github.com/sdzbzyh/pa220-openwrt/blob/801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8/u-boot/arch/mips/include/asm/arch-octeon/cvmx-pow.h) 说明非等待 work request 对无 work 立即返回，但 `cvmx_pow_work_request_sync()` 在请求前仍调用 `cvmx_pow_tag_sw_wait()`；驱动的空队列分支还可能执行 PHY/link 查询和设置。仅将参数改为 NO_WAIT 不能证明整个 poll 有界；本轮不修改底层驱动。

### 验证

- `bash tests/host/http_lifecycle/run.sh`：生命周期与控制层 **209 checks / 0 failures**；前台 HTTP 模拟 PASS；HTTP **161 / 0 / 29 scenarios**；callback/ARP 判断在两种配置下分别 **8/0、9/0**。`bash tests/host/http_lifecycle/run-service-sanitized.sh`：**209 / 0**（ASan/UBSan）。固定驱动和完整 `net_init()` 仍未在 fixture 中执行，后者清 handler 的副作用为有针对性的 mock。
- DHCP core **71 / 0**、adapter **22 / 0**（含 sanitizer）、命令 dispatch PASS，`git diff --check` PASS。没有 OCTEON 目标构建、新镜像、设备验收、远程发布或持久化写入。

## 交付请求后的补充：目标构建阻塞与 console mux（2026-11-29）

用户要求本轮直接交付自动 DHCP/HTTP 与 CLI 并发测试镜像。**尚未实现该交付，不能用旧镜像冒充**。

- 成功在隔离的 `external/pa220-openwrt` 检出固定上游 `801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8`；直接运行 `./build-pa220.sh` 返回 `mips64-octeon-linux-gnu-gcc not found`。GitHub Release API 可读，SDK 资产当前报告 SHA-256 `cd8cd3232078094c89accf32a82a13e7847e3466c94e9b5e12dd11b741102d99`；通过 API 请求小型校验文件时重定向后仍 EOF，原因未确认。没有下载或校验 SDK，也没有完成目标编译、链接或生成本轮镜像。
- `gh run list` 能读取现有 Actions 记录，但该会话分支尚未在远端出现；已有 workflow 的 `workflow_dispatch` 可以作为候选，不等同于已验证能成功触发或取得 secret。为了执行准确的当前源码构建，需要先在会话分支发布完成的改动，并确认 Actions 权限与密钥，不应以旧 run/旧 artifact 代替。
- 固定 PA-220 配置启用 `CONFIG_CONSOLE_MUX` 和 `CONFIG_NETCONSOLE`。真实 netconsole 的 `nc_tstc()` / `nc_getc()` / `nc_send_packet()` 可调用 NetLoop 或使用共享 `NetTxPacket`；仅包住 `cmd_call()` 并不足以保护网络栈。实验控制层增加准入检查：检查实际 stdin/stdout/stderr 路由，在 mux 和非 mux 模式下均要求每一路只有 `serial`；拒绝时不向可能联网的 console 打印。服务运行期间 console 路由变更仍需由未来完整调度协议隔离；当前没有生产调用者或自动启动。
- 固定 `octeon_pa220.h` 指定 `CONFIG_BOOTDELAY=2` 和 OpenWrt eMMC `CONFIG_BOOTCOMMAND`，同时定义 `CONFIG_ENV_IS_IN_SPI_FLASH`；虽然文件开头注释声称环境只在 RAM，实际配置不能证明这一点。`process_boot_delay()` 还接受环境/FDT 覆盖。故不能假设新镜像会默认进入 CLI，也不得假设 `saveenv` 无持久写入风险。交付前需有经验证的测试镜像启动策略，禁止意外 Linux handoff，且仍不得执行 `saveenv`、SPI/eMMC 写入；不能通过只设默认 `bootdelay=-1` 就假设环境和 FDT 无法覆盖。
- `bash tests/host/http_lifecycle/run.sh`：非 mux **219/0**，HTTP 161/0；`bash tests/host/http_lifecycle/run-service-sanitized.sh`：启用 mux、ASan/UBSan **220/0**；均为 mock，不能替代实际 console 驱动。full-build workflow 增加先执行这些 Host 和 DHCP 回归，尚未在 Actions 执行。
- 尚缺的交付门包括：资源所有权闭环及失败恢复、实际 MGT RX/CLI 延迟边界、board/两条 readline/命令分发接入和对应集成测试、安全启动策略、目标构建与 RAM-only 验收。不能直接启用已有实验控制层而声称用户目标已实现。

### RAM-test 启动策略增量

- 用户已批准在完成代码及 Host 测试后提交、推送当前会话分支并触发 Actions；尚未发布或触发，因为 P4-7 接入与交付门尚未完成。授权不包含设备持久写入。
- 新增 `patches/pa220/0008-pa220-ramtest-disable-autoboot.patch`：针对固定 PA-220 配置编译时取消 `CONFIG_BOOTDELAY`、`CONFIG_PREBOOT`、`CONFIG_UPDATE_TFTP`。固定 `main.c` 中相关自动路径受这些宏控制，因此此策略不依赖可被环境/FDT 覆盖的负数 bootdelay。它改变该项目后续 PA-220 构建的默认启动策略，供 D-028 阶段直接进入 CLI；**不删除手动 boot 命令、不禁用 `saveenv`，不证明其他平台启动路径或原厂 stage2 不会执行写入/启动**。P9 恢复启动管理前须重新设计。
- 在已配置的固定源码 checkout 中运行 `bash tests/host/pa220-boot-policy/run.sh`：Host 预处理检查实际 `config.h` 展开，分别覆盖无预定义与预定义这三个宏时最终均被取消，同时确认 SPI 环境和 netconsole/mux 配置仍存在；PASS。先前尝试没有 OCTEON 编译器的重复 `make octeon_pa220_config` 在 Makefile 解析阶段输出编译器错误但仍返回 0，**不计为目标配置或构建成功**；本测试本身不再调用 make。`pa220-p5-2c-octeon.yml` 已加构建完成后的同一配置检查，尚未运行。

## 当前进度的远程构建验证（2026-11-29）

用户明确允许立即推送会话分支并运行 Actions。提交 `fe70e7800b139648ce926454cb0aaeea9a132f72` 已推送至 `arena/c9552be4-uboot-qsdk12-5-build`，通过 GitHub API 验证远端 HEAD 且逐一读取比对本提交全部 32 个变更文件。执行 [Actions run 46255591060](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46255591060)，事件 `workflow_dispatch`，其 `headSha` 与上述提交一致；run API 和各步骤 conclusion 为 **success**：Host 生命周期/console mux/DHCP/dispatch、固定 SDK 下载并核验、固定 PA-220 完整构建和证据上传均成功。artifact ID `15307438061`，ZIP digest `sha256:53be4a7350cb98dd9ea5d29db947d84a685778667cae00974dfbaae84fa32733`；这是 GitHub API 返回的 artifact digest，不是其中 BIN 的哈希。沙箱通过 `gh run view --log` 读取日志时重定向返回 EOF，无法在本地核实构建日志或镜像字节，具体原因未确认；上面的成功状态来自 GitHub run/step API，不能将 artifact digest 写成 BIN digest。

**此提交仍未接入自动服务和 CLI 调度。** 尽管当前源码的目标构建成功，所得 artifact 不能作为 P4-7 自动服务验收镜像，亦不要求用户下载或上机。仍需实现调度、互斥及失败恢复，并在新提交上重新通过 Host、目标构建及安全启动验证，再安排 RAM-only 实机验收。实机不是编写这些代码的前提；MGT 收包及串口延迟、隔离、DORA/HTTP 共存仍需要最终实机验证。

## 协作调度实验增量（2026-11-29）

以下为实验性接入，不覆盖上文各阶段的历史结果。`build-pa220.sh` 原有的按名称遍历 `patches/pa220/*.patch` 会自动按序应用 0008–0010；无需新增硬编码列表。固定 `boards.cfg` 为本板配置提供 `CONFIG_OCTEON_PA220`，配置预处理测试现明确检查该宏。

- 0009 保留 `board_enter_cli()` 的 LED/CPLD 逻辑并在返回后尝试启动；readline 编辑及非编辑路径在等输入时协作轮询；`cmd_call` 为每个经过 `cmd_process` 的命令及嵌套命令暂停并在最外层恢复。前台模式仍可单独使用；`pa220 web status/start/stop` 用于控制，正常命令期间连接和租约会被丢弃，状态命令执行时可能显示 PAUSED。完整回滚后的启动失败可由显式 start 重试；清理不完整或 RX 所有权异常会锁存失败，只允许 help、printenv、status，需重启恢复。该限制并非安全沙箱。
- 固定 `NetReceive` 在 UDP 路径无条件调用 netconsole 接收函数，即使 console 路由仅 serial。0008 额外关闭 `CONFIG_NETCONSOLE`，避免此测试构建通过维护网接受 netconsole 命令；console mux 保留且运行时仍检查实际路由。关闭 netconsole 是测试策略变化，不影响串口、未删除 `saveenv` 或手动启动命令。
- 0010 为 CLI 协作接收使用 POW `NO_WAIT`，对非 MGT ingress port work 直接释放，空队列限频 PHY 查询；普通前台/其他驱动接收路径仍使用原 WAIT。由源码可见设备 `priv->port` 来自 `cvmx_helper_get_ipd_port`、WQE getter 是 ingress port，但 **CN70xx/AGL 映射和共享 POW 队列的设备行为未验证**；丢弃其他端口 work 要求无其他消费者，代码没有通用独占锁。`cvmx_pow_tag_sw_wait`、PHY/发送路径仍可能阻塞，尚无最坏延迟保证。不能由目标编译或 Host mock 证明硬件隔离及实时性。
- 非 serial console 准入失败不再通过可能网络化的 console 打印；意外当前设备变化时拒绝继续收包并锁存未知状态。活动回调/ARP 检查只是观察，不是完整所有权机制。涉及异步网络消费者、同值/ABA 环境竞争及异常长跳转的行为仍需进一步证明；实验镜像只应在隔离、可恢复、RAM-only 条件下研究，当前不视为已经通过设备验收。
- 本地验证：生命周期非 mux **235/0**、mux ASan/UBSan **236/0**，HTTP **161/0**，callback/ARP **8/0、9/0**；从实际 0009 命令 hunk 提取编译并链接生产控制器和 mock 的嵌套/失败/重试测试 **26/0**；0008–0010 对固定源文件正向及反向 apply check 通过。测试不执行真实 POW、实际串口、Hush 调度或网卡。目标构建与设备验证以本增量后续实际运行结果为准。

### 协作调度 OCTEON Actions 实验构建结果

提交 `e19585560384508f99b41db3b2247002dc4df558` 的 [run 46256588004](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46256588004) 成功：Host、SDK 校验、固定源码目标构建与链接、符号检查及上传均成功。为了在无法从沙箱读取 artifact 的情况下可核对 BIN 摘要，仅 workflow 增加构建产物比对与 annotation 的提交 `e0327361db532068eed03c32f14d28e38ff711b7` 再执行 [run 46256749439](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46256749439)，所有步骤成功，构建提交 SHA 与预期一致。

- `u-boot-octeon_pa220.bin`：**1,412,104 bytes**；Actions build annotation 报告 SHA-256 **`69c415fdcdf80446466d43fe833acb133ce8c4a2367528d0d04ecf6b196c582e`**，build 中 `cmp` 检查 source BIN 与上传目录 BIN 一致。沙箱下载该 run 的 artifact 时重定向 EOF，故没有独立读回实际文件；使用者应在下载后自己校验大小和 BIN SHA。
- artifact `pa220-p5-2c-octeon-e0327361db532068eed03c32f14d28e38ff711b7`，ID `15307469368`；API 返回 ZIP digest `sha256:6381c46b1f362fb8d863c1b9c27e89af4e5bd9e678c7969a92c2142902b173c3`，不能当作 BIN digest。
- 此镜像启用实验性自动调度且禁止 autoboot/preboot/update-TFTP 和 netconsole；**尚未通过实机测试或资源独占证明，不是正式交付**。测试只可在隔离 MGT、无其他网络消费者、RAM-only 和串口可恢复条件下进行；历史 0x81000000 启动路径不是任意系统/设备的安全证明。保留现有 board LED/CPLD 启动逻辑；无 SPI/eMMC 写入授权，不执行 saveenv、刷写或 Linux/PAN-OS handoff。实机需收集全程启动串口、首次无需串口命令的 DORA、实际 IP/HTTP、CLI 命令与暂停恢复、停启及重连结果，异常立即停止。

### 设备测试首条现场反馈

用户确认可以使用串口、历史 RAM 启动方式及 PA-220 MGT 与测试电脑的隔离直连；明确允许本轮启动期的 CPLD LED 寄存器 7/6 写入和寄存器 d watchdog 位脉冲，不包括持久化存储写入或保存环境。用户报告设备已经启动，串口末尾如下：

```text
pa220 web: RAM-only DHCP server enabled on MGT octrgmii0
Pool: subnet .100-.107, lease 3600s; use a direct cable or isolated VLAN
pa-220# octrgmii0: Down (port 24) (AGL)
octrgmii0: Up 1000 Mbps Full duplex (port 24) (AGL)
pa-220#
```

该反馈表明已观察到服务启用提示和 AGL 链路由 down 变为 1000 Mbps full duplex；尚未核实本次加载文件的哈希、完整启动日志和 DORA/HTTP/CLI 行为，不能把输出本身当成自动 DHCP、隔离或并发验收 PASS。后续先在不发串口命令的状态下观察 PC 的 DHCP 和 HTTP，再测试 CLI 并记录暂停恢复；遇到异常或不能确认隔离立即停止。

用户随后反馈：测试电脑已获取 IP 地址，网页可打开；串口无后续输出。用户提供的 Kingfisher 日志显示 TFTP 加载 `u-boot-octeon_pa220.bin` 到 `0x81000000`，传输 **1,412,104 bytes（0x158c08）**，随后执行 `inv_icache` 和 `go 0x81000000`。大小与 Actions 实验 BIN 一致，但仅凭大小不能识别镜像，用户尚未计算 SHA-256；尚未提供实际地址、DHCP 包或 HTTP 页面细节，也尚未实测该次自动服务与串口命令共存。当前这是用户现场报告，不应提升为完整 P4-7 验收或资源隔离证明。

用户继续报告：执行 `pa220 web status` 时输出 `PAUSED (command active)`，返回前出现 MGT DHCP 服务重新启用提示，执行后网页仍可打开。这支持一次串口命令期间的暂停及命令后 HTTP 恢复；不能单独证明长时间交互、连续 TCP、不间断 DHCP 租约、失败恢复或完整资源互斥。用户尝试校验哈希时把路径写作 `Read-Host` 的提示文本并直接回车，得到空变量，故 **SHA-256 尚未验证**；Wireshark 尚未运行。

用户提供 Windows `Get-Item` 和 `Get-FileHash` 结果：TFTP 目录下的 `u-boot-octeon_pa220.bin` 大小 1,412,104 bytes，SHA-256 `69c415fdcdf80446466d43fe833acb133ce8c4a2367528d0d04ecf6b196c582e`，与 Actions build annotation 一致。此前设备 TFTP 记录传输大小一致；这是对电脑端文件及传输长度的现场报告，不是设备 RAM 内容的独立 SHA 校验。自动 DHCP 获取地址和 HTTP、一次 status 命令后 HTTP 恢复均已获用户报告；实际 PC IP、抓包及 stop/start、重连、失败路径尚待测试。用户暂时离开，后续从此节点继续；不得假定设备在离开期间持续开机或其网络和 RAM 状态不变。

用户返回继续测试，报告测试电脑获得的 IPv4 地址为 `192.168.1.100`。此处仍未确认电脑侧的 DHCP server identifier、抓包、设备当前是否仍在同一次 RAM 启动，以及停止/重启和重连结果；不能仅凭客户端地址确定服务器地址或声称上述验收已完成。

用户执行 `pa220 web stop` 后，`pa220 web status` 输出 `pa220 maintenance: OFF`；随后 `printenv ethact ipaddr netmask ethrotate` 报告 `ethact=octrgmii0`，其余三个变量未定义。该次尚无服务开始前精确环境快照，不能因此声称恢复前后一致。停止后网页访问结果及重新启动结果尚未报告。

用户补充：服务停止后浏览器无法加载 `http://192.168.1.1/`；执行 `pa220 web start` 后串口显示 MGT RAM-only DHCP 服务启用及地址池提示，网页可再次打开。该现场反馈支持一次服务停止/重新启动的 HTTP 行为；不等同于新一轮 DHCP DORA、精确环境前后对照或断线重连验证。

用户完成一次重复启停和拔插：第二次 `pa220 web stop` 后 `printenv ethact ipaddr netmask ethrotate` 与前一次停止后的输出一致，即 `ethact=octrgmii0`、其余三项未定义；随后 `pa220 web start` 输出 DHCP 服务启用提示。拔插 MGT 网线后，串口记录 `Down (port 24) (AGL)`、`Up 100 Mbps Full duplex (port 24) (AGL)`，电脑仍为 `192.168.1.100` 且网页可打开。第一次启动用户报告 1000 Mbps，第二次拔插后报告 100 Mbps；速率变化的原因尚未核实。该结果支持一次启停后环境快照一致和一次链路/HTTP 恢复；并不能证明启动前的所有环境恢复或重新发生完整 DHCP DORA，用户电脑可能保留旧租约。

用户通过 Windows 查询报告 `192.168.1.100/24` 所属接口为 `以太网`、ifIndex 16，Realtek PCIe GbE，状态 Up；另有 WLAN 及其他虚拟接口。Wireshark `dumpcap.exe` 位于 `D:\Program Files\Wireshark\dumpcap.exe`，`dumpcap -D` 可列出接口，但中文显示发生乱码；抓包接口必须与 Windows InterfaceGuid 核对，不能仅凭乱码猜测。后续任何释放/续租必须限定用户确认的隔离 MGT 网卡，避免影响 WLAN 或其他接口；抓包和新一轮 DHCP 尚未执行。

Windows 检查确认测试接口 GUID 与 dumpcap 列表第 6 项一致；该接口 DHCPEnabled=True，DHCP server 为 `192.168.1.1`，IPv4 为 `192.168.1.100`。用户运行 Wireshark dumpcap，报告 UDP 67/68 过滤下捕获 5 包、驱动和 dumpcap 报告 0 丢包；尚未收到或解析文件，也未收到此次 release/renew 命令输出，不能据此判定抓到了完整 DORA。用户提出通过仓库上传；已准备 `reports/pa220/P4-7/physical-evidence/` 目录，等待原始 `p4-7-dhcp.pcapng`。

用户上传原始抓包，并报告抓包期间在测试网卡执行了 `ipconfig /release` 和 `/renew`、之后网页仍可打开。用户提交 `a01fd23fa806ccdab2ebc3f70cf827e427561e8b` 已快进合入当前分支；原始文件 2,348 bytes，SHA-256 `a1f20b3c95912cb1d22f39745750dd880c0ae14e7d78dc29db551e2f3a093bc1`，本地文件与 GitHub API 读回一致。用 dpkt 1.9.8 解析的 [抓包报告](physical-evidence/DHCP-CAPTURE-ANALYSIS.md) 显示 5 帧依次为 RELEASE、DISCOVER、OFFER、REQUEST、ACK；DORA 统一 xid `0x98aa3fdb`，server `192.168.1.1`，client `192.168.1.100/24`，lease 3600 秒。OFFER/ACK 的源 MAC 与此前记录的 MGT MAC 一致。该抓包发生在显式 stop/start 之后，不是首次自动启动时的 DORA；首次无串口预操作获取地址及网页的证据仍为用户现场报告。释放/重新获取与网页成功、重复启停以及一次链路重连已有现场证据，但不证明 POW 独占、非 MGT 隔离、所有故障路径或延迟上界。

## 待定位：串口输入时连续 HTTP 请求出现超时

用户报告在串口输入 `help` 但尚未提交时，按要求连续发出 3 次 PowerShell HTTP 请求，结果为 HTTP 200、超时、HTTP 200；按回车执行命令后出现维护服务重新启用提示，网页随后可以打开。故串口空闲输入时的连续 HTTP 稳定性**未通过**，不能将单次网页可用当作所有请求均成功。此轮没有 TCP 抓包，不能断言第二次超时原因，也不能从第三次成功推断问题消失。

源码审计发现一个值得验证的候选：TCP 引擎只有单个连接槽（`u-boot/net/tcp.c`），主动关闭后可能进入 `TCP_CORE_TIME_WAIT`；`TCP_CORE_TIME_WAIT_MS` 为 60000，期间不同四元组的新连接不会被该连接接受。其他可能包括重传、FIN/ACK、客户端或链路问题。必须通过同时记录正常空提示符与部分输入阶段的 TCP/ARP 包和请求时长区分，不能先将该候选写成已确认根因，也不能直接绕过 TIME_WAIT 而忽略旧连接包的隔离。

用户上传比较抓包（提交 `29169da9c79a1008c5f859ec874502da46e4f176`），报告阶段 A 空提示符三次 200（244/104/107 ms），阶段 B 输入 help 未回车三次 200（106/109/108 ms），命令后出现 DHCP 服务重新启用提示。原始 pcapng 17,052 bytes，SHA-256 `28f7a0910a0f2a732cc4c3350a8a7c0422dcc49d414bec8953005d72c6cd768d`，GitHub API 与本地字节一致。详见 [HTTP 与串口抓包分析](physical-evidence/HTTP-CLI-CAPTURE-ANALYSIS.md)：六条 TCP 均有完整 HTTP 200/Content-Length 及关闭交换，均由客户端先发 FIN；这一轮未复现前次请求超时，也没有运行出服务端主动关闭的 TIME_WAIT 路径，不能声称已解决前次失败或证明延迟上界。

新增 `tests/host/http_lifecycle/test_timewait_slot.c` 使用生产 TCP core 做 Host 特性描述：服务端先关闭、进入 TIME_WAIT 时，不同来源端口的新 SYN 被忽略，直至 60 秒超时后才接受；**19 checks / 0 failures 表示已重现当前限制，不表示产品验收通过**。与原始设备失败是否有关仍未知；修复需要安全保留旧四元组/延迟包处理和新的并发准入，并进行单元、集成及设备测试，不能仅缩短或删除 TIME_WAIT。Host 主回归通过：非 mux 235/0、HTTP 161/0、callback/ARP 8/0 与 9/0，前台 fixture PASS；生产代码未因该调查更改。

### 设备主动关闭复现与实验修复

用户上传 [主动关闭抓包](physical-evidence/p4-7-http-activeclose.pcapng)（`1406d7c8b93bd0fb2da05370c0a7c15a2f1a85de`），大小 6,576 bytes，SHA-256 `830dcd6470fbd79f3658d3856af17552665816bb5e9c02811046eb5130d4b33a`，本地与 GitHub API 字节一致。用户报告服务端关闭后收到 1,329 字节、立即请求超时、等 65 秒后 HTTP 200。解析显示服务端先 FIN 并完成关闭；2 秒后新端口的 SYN 在约 7 秒内重传四次，抓包无 SYN-ACK；约 77 秒后新端口握手并 HTTP 200。设备结果与 Host 可重复的单槽 TIME_WAIT 限制相符；只能证明此受控路径，不能反推最初未抓包的偶发超时原因。完整帧说明见 [抓包分析](physical-evidence/HTTP-ACTIVE-CLOSE-ANALYSIS.md)。

实验性修复：Web 前台/协作服务仍只允许一个活动 HTTP 连接，但将到达 TIME_WAIT 的旧连接四元组、序号、期限和绑定 L2 peer 移入最多 64 条静态隔离记录，使不同四元组可立即使用活动槽；旧四元组在到期前不允许重用；旧 FIN 重传在 IP/端口/MAC 匹配后获得 ACK 并延长 TIME_WAIT，RST/SYN 不删除记录。满表不淘汰任何未过期记录，保留活动槽 TIME_WAIT 直到有空间或到期，因而可有限度退化而非无界分配；多活动客户端、表饱和后的可用性仍不保证。scratch TCP 缓冲放静态区不占启动栈。服务暂停/停止仍会清空活动连接和隔离表，与现有 P4-7 暂停语义一致，**不保证跨服务重启的 TIME_WAIT 连续性**。TCP core 同时补全同时关闭 CLOSING→TIME_WAIT 的期限，并在 TIME_WAIT 限定匹配的 FIN 重传重 ACK，忽略 RST/SYN。

本地 Host：原生命周期非 mux 235/0、mux ASan/UBSan 236/0、HTTP 161/0、callback/ARP 8/0 和 9/0、真实 cmd_call hunk + mock 控制器 26/0、DHCP core 71/0 与 adapter 22/0。新 core TIME_WAIT 测试 **38/0**、实际 Web 分发 + mock 网络的隔离表测试 **98/0**；两者原生与 ASan/UBSan 均通过，覆盖不同 IP/MAC 新请求实际 HTTP 200、旧 FIN ACK 和期限延长、旧 SYN/RST 与错误 MAC、同时关闭、表满不覆盖、过期与时间回绕、stop 清理。核心单槽本身仍不接收第二个并发活动连接，Host mock 不验证实际网卡、POW 所有权或设备定时。固定 OCTEON 目标构建、BIN 哈希和新镜像实机回归以本次提交后的 Actions/设备结果为准。

修复提交 `e94cd2bc2df6dcfda7a210e78bfe2e0502c2badf` 的 [OCTEON run 46356615505](https://github.com/sdzbzyh/uboot-qsdk12.5-build/actions/runs/46356615505) 结论 success；Host（含新增 TIME_WAIT 原生与 sanitizer）、固定 SDK 校验、完整目标构建/链接/符号、测试镜像比对及 artifact 上传步骤均成功。构建 annotation 报告 `u-boot-octeon_pa220.bin` 大小 **1,413,032 bytes**、SHA-256 **`8e17b51da5b4400404c1e776cace0a21700a2e782fc3998284dc74a0e94d6d58`**，build 内 `cmp` 校验 source 和输出目录 BIN 相同；本沙箱未独立读回 artifact 中 BIN。artifact `pa220-p5-2c-octeon-e94cd2bc2df6dcfda7a210e78bfe2e0502c2badf`，ID `15348756991`，GitHub API 返回 ZIP digest `sha256:e8ef055de17f40151097267910fe6f30455e8c27682190794a9296c3a6bd4cfa`，不可误作 BIN 摘要。

此修复镜像未在设备验证；需用户校验下载 BIN 后经已核实的前级 RAM-only 启动流程加载，先观察自动 DHCP/HTTP，再在相同抓包条件下重复主动关闭+立即新请求；应优先验证连续可用及旧 FIN 安全，不能将之前运行在旧镜像上的结果迁移到新镜像。保留不写 SPI/eMMC、禁止 saveenv 和不启动 PAN-OS/Linux 的限制。未证明 POW/外部消费者独占或 Poll 最坏延迟。

用户报告已从新 U-Boot 启动；其 TFTP 目录中的 BIN `Get-Item` 为 1,413,032 bytes，`Get-FileHash` 为 `8e17b51da5b4400404c1e776cace0a21700a2e782fc3998284dc74a0e94d6d58`，与修复构建 annotation 一致。用户提供的 `version` 输出为 U-Boot 2013.07、build time Nov 30 2026 04:59:50、Cavium SDK build 52；命令后打印 MGT RAM-only DHCP 启用提示。此证据为用户报告与电脑侧文件哈希，不是对设备内 RAM 镜像字节的独立哈希；新镜像的 DHCP/HTTP 连接和主动关闭修复仍须重新实测，旧镜像测试结果不可直接套用。

用户上传修复镜像复测抓包（`16229088d50e7f36ef80f4c8ca59721abf0ee0b0`），报告服务端关闭后收到 1,327 bytes，立即及等待 65 秒后的 HTTP 请求均返回 200。原始 `p4-7-http-activeclose-fixed.pcapng` 8,916 bytes，SHA-256 `00c2fedb78b5a7a7b65762b8ce996bc0133678243bb103916f6a2ac2ca73895d`，本地与 GitHub API 读回一致。解析显示首连接 port 5748 完整 HTTP 200 且服务端先发 FIN，最终 ACK 后约 1.60 秒 port 5750 完成握手及 HTTP 200；65 秒后 port 5765 亦 200，三次 body 均与 Content-Length 一致。对照修复前抓包，**受控主动关闭后立即重连这一实机路径通过**；详情见 [主动关闭分析](physical-evidence/HTTP-ACTIVE-CLOSE-ANALYSIS.md)。这不证明最初未抓包的偶发超时已解决，也不证明 TIME_WAIT 旧 FIN、表满及重启语义在设备上均正确；这些仅有 Host mock 覆盖。POW/网卡所有权和串口延迟上界仍未证明，不能将 P4-7 整体宣称完成。

用户上传修复镜像的 DHCP/CLI 抓包（`eaf51f64a62de50424b2f7ba5b0f4729b9d4f7bd`），报告输入 `help` 未提交期间 release/renew 后电脑获得 `192.168.1.100`，执行命令前后网页均可打开，命令后串口显示维护服务重新启用提示。原始 `p4-7-dhcp-cli-fixed.pcapng` 2,348 bytes，SHA-256 `c2294c17efcc4b6ed3ad0e6bda87c2cabaa65f837b59eb9e844fe0e130f2a685`，GitHub API 与本地读回一致。dpkt 解析为 RELEASE 后完整 DORA，四个 DORA 帧均 xid `0xae776309`、MGT server `192.168.1.1`、客户 `192.168.1.100/24`、租期 3600 秒；OFFER/ACK 源 MAC 与此前 MGT 一致。详细帧见 [DHCP/CLI 修复镜像分析](physical-evidence/DHCP-CLI-FIXED-ANALYSIS.md)。串口阶段和网页访问是用户报告、不是该仅含 DHCP 的抓包直接证明；仍不能证明初次上电自动 DORA、其他网络命令真实互斥、设备所有权或 Poll 延迟上界，也不能归因先前未抓包 HTTP 偶发超时。

### 网络命令互斥：下一实机切片的源码预审

读取固定上游 `801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8` 的 `common/cmd_net.c`、`net/net.c`、`net/ping.c` 和 `net/arp.c`：`ping` 经 `NetLoop(PING)` 初始化/停止 Ethernet；正常成功、超时失败和 Ctrl-C 路径均进入 handler/timeout 清理，ping 超时为 10 秒。ping 总是先发送 ARP，ARP reply 会清除 `NetArpWaitPacketIP`；但 ping timeout 本身和通用 FAIL 清理不显式清该 pending IP，若未收到 ARP 回复可能阻止维护控制层重新准入。固定源码还可能在网络重试中切换网卡，现场测试前需在 RAM 设置 `ethrotate=no` 并核对 `ethact=octrgmii0`。这是源码路径审计，不是固定目标实机结果；不得以测试自然而然视为成功，也不能假定 Windows 防火墙必然回应 ICMP。下次可在隔离链路针对现有 PC 地址进行 RAM 环境快照、显式临时配置及 ping，验证命令返回后服务是否自动恢复；如报告 ARP busy 或恢复失败必须停止并保存日志，不能直接覆盖网络状态或执行持久化操作。

用户上传修复镜像 ping 抓包（`8f961acc3508c58874c73a18ec5c977162793ce2`），并报告停服务后快照为 `ethact=octrgmii0`，`ipaddr`、`netmask`、`ethrotate` 未定义；临时在 RAM 设置 `.1/24` 和 `ethrotate=no`，启动服务后运行 `ping 192.168.1.100`，串口输出使用 `octrgmii0`、主机存活，随后出现 MGT DHCP 服务重新启用提示；用户报告网页可打开。原始 `p4-7-netloop-ping-fixed.pcapng` 840 bytes，SHA-256 `412f15c53a5305c4b0370702263cf464cfd8fee7cb1c59ee4a1b1812874c2c43`，本地与 GitHub API 字节一致；dpkt 解码为 MGT 的 ARP request、PC 的 ARP reply、MGT ICMP echo request 和 PC echo reply，地址、MAC、ICMP ID/序号匹配，详见 [NetLoop ping 分析](physical-evidence/NETLOOP-PING-FIXED-ANALYSIS.md)。抓包不独立证明服务暂停、串口提示或 HTTP，后两者是用户报告；该次成功路径不覆盖无 ARP 回复时可能残留 pending 的风险、超时或 Ctrl-C 等失败路径，也不证明通用网络资源独占。随后用户执行 stop，在 RAM 清除本次三个临时变量，并核对 `ethact=octrgmii0`、`ipaddr`、`netmask`、`ethrotate` 均未定义，与本次测试前 stop 后快照一致；再次 start 打印 RAM-only DHCP 服务启用提示；用户随后报告最终重启后网页可用。网页及串口输出为用户现场报告，该 ARP/ICMP 抓包不含这些观察。禁止 `saveenv` 或其他持久化写入；P4-7 不可据此宣称整体通过。

对网络命令失败风险进一步静态复核：固定上游 `NetLoop` 的 Ctrl-C 路径明确把 `NetArpWaitPacketIP` 清零；但 `ping_timeout()` 仅 halt Ethernet 并置 FAIL，而 `NETLOOP_FAIL` 调用的 `net_cleanup_loop()` 只清 handler/timeout，不清 pending IP。`ArpInit()` 也仅在 `net_init()` 首次调用时执行。若 ping 超时发生时 ARP 仍 pending，控制器的 admission check 可能拒绝恢复并显示 network callbacks or ARP busy；实际还受 ARP 重试和 NetLoop 状态转换影响，不能据此断定每次无响应都会进入该路径。当前成功 ping 的 ARP 已收到回复，不覆盖该条件。此为静态分析，不是新设备故障或测试结果；不要通过绕过检查、盲目清除共享状态或安排故意超时来假定恢复安全，需先设计所有权明确的修复与 Host/设备验证方案。

### 并行完成：TFTP PUT 源范围与数据外传静态审计

按路线在不依赖 P4-7 失败路径验收的前提下推进 P4-2 遗留项：从 GitHub API 逐文件取回固定 upstream `801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8` 的 `net/tftp.c`、`common/cmd_net.c`、`net/net.c`、`common/cmd_bootm.c` 及两个板级配置头（SHA-256 记录于报告），完成 PUT 读路径审计并新增 [审计报告](../P4-2/TFTP-PUT-SOURCE-RANGE-AUDIT-2026-11-30.md)。要点：`do_tftpput` 的 `save_addr`/`save_size` 仅做进制解析，整个 PUT 路径不调用 `octeon_load_range_check`；`load_block()` 的 `NetBootFileXferSize - offset` 为 32 位无符号减法，offset 超出声明 size 时回绕并整块读取（读出的 RAM 内容经 `NetSendUDPPacket` 外传）；服务端 ACK 块号无条件采纳（tftp.c:486–493）、OACK blksize 无上限，可把读取位置推到声明末尾之上约 96 MiB；PUT 失败路径经 `restart()`/`NetStartAgain()` 在 `netretry` 未设置时默认无限重启。另确认 PUT 成功不自动 boot（仅 `autostart=yes` 时）且不写任何持久介质。新增 Host 表征 `tests/pa220/tftp-put-audit/run.py`（伪造 memcpy，不解引用被测地址）在 native 与 ASan/UBSan 下 6 checks / 0 failures 复现回绕与块 0 负偏移。未实现任何 PUT 修改、未在设备执行 PUT；修复选项与验收门见报告"后续选项"，任何实现须走 pinned 补丁生成器、正逆 apply、Host 回归、Actions 构建及另行授权的实机 PUT 流程。
