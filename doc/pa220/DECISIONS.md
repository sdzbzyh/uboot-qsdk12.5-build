> **历史文档（最后更新 2026-12-01）。** 其中的状态、分支名和“不得 / 必须 / 禁止”只对当时的阶段有效，不是现行规则。现行规则见根目录 AGENTS.md，当前任务见 reports/pa220/K8/ 下最新的 RESUME 接续文档。

# PA-220 U-BootKit 决策记录

本文件记录已经形成的项目约束。新增或修改决策时，注明日期、理由和影响范围。

## D-001：PA-220 使用独立 U-Boot 源码树

- 日期：2026-11-14
- 决策：不把 PA-220 OCTEON 板级代码直接混入 Qualcomm QSDK U-Boot 2016 构建目标。
- 理由：PA-220 使用 Cavium OCTEON SDK 5.1/U-Boot 2013.07、MIPS64 工具链，与 Qualcomm IPQ 构建链不同。
- 影响：通过独立的 build-pa220.sh 构建；原有 build.sh 和 Qualcomm 设备目标保持不变。

## D-002：固定 PA-220 上游源码基线

- 日期：2026-11-14
- 决策：PA-220 U-Boot 子树固定在 801717ba6a8a59ed2cfd53bf3e1b19841fecd2e8。
- 理由：保证补丁和构建结果可重复。
- 影响：升级源码必须作为独立变更评估，更新基线、补丁和测试记录。

## D-003：保留 Qualcomm 主线

- 日期：2026-11-14
- 决策：不修改集成仓库 main；PA-220 工作放在独立开发分支。
- 影响：本 P0 文档提交落在 feature/pa220-ubootkit-web，不得将其自动合并到 main。

## D-004：默认 RAM-only 测试

- 日期：2026-11-14
- 决策：使用原厂 U-Boot TFTP 将自定义 U-Boot 加载至 RAM 执行，优先于 SPI 持久化安装。
- 理由：PA-220 自定义 U-Boot 是 Stage 3，仍需原厂前级完成 DRAM 初始化；RAM 测试不改变持久化启动链。
- 禁止项：未获独立批准前不执行 saveenv、sf erase/write/update 或 CPLD 写操作。

## D-005：区分链接地址与 RAM 加载地址

- 日期：2026-11-14
- 决策：0xC0000000 是配置中的链接/镜像头地址；0x81000000 是安装资料中的 TFTP RAM 加载地址。
- 影响：文档、命令和测试记录不得混用二者。

## D-006：环境变量持久化位于 SPI NOR

- 日期：2026-11-14
- 决策：当前 PA-220 配置的环境主区为 0xe00000，冗余区为 0xe10000；saveenv 会写 SPI。
- 影响：查看环境可以作为诊断；保存环境不能被描述为 RAM-only 操作。

## D-007：先实现只读维护，再引入写操作

- 日期：2026-11-17
- 决策：现有 pa220、pa220 status、pa220 env 补丁定位为只读信息命令。
- 影响：Web 初版只读；上传先进入 RAM；eMMC 安装与 SPI 维护必须拆分为独立节点。

## D-008：当前 P0 文档承接分支

- 日期：2026-11-18
- 决策：本轮 P0 文档落在 feature/pa220-ubootkit-web，审计发现该分支相对 feature/pa220-octeon 前进 7 个提交，并包含维护命令补丁、补丁应用逻辑和维护路线草案。
- 影响：这不改变既有分支的历史，也不表示 feature/pa220-ubootkit-web 已成为唯一长期分支。后续应在 P1 节点明确开发分支整合策略。

## D-009：功能状态必须分层标记

- 日期：2026-11-18
- 决策：区分源码配置、补丁已实现、构建通过、RAM 启动通过和实机功能通过。
- 理由：配置存在或编译成功均不能证明硬件功能正确。

## D-010：RAM 接收和 ELF segment 写入统一受运行时 __tmp_load 边界约束

- 日期：2026-11-18
- 决策：TFTP block、HTTP chunk、完整 HTTP payload reservation 和 ELF segment 目标写入统一使用一个写入前范围验证入口；唯一权威范围来自运行时 `cvmx_bootmem_find_named_block("__tmp_load")` descriptor。
- 理由：`loadaddr`/旧 globals/固定地址都不能独立证明 named block 仍存在或仍有效；TFTP 当前 memcpy 前无检查，ELF64 loader 当前也没有 segment 目标范围保护。
- 实施要求：每次查询立即复制 static descriptor 字段；检查 descriptor 与 globals 一致；使用 checked add/multiply 和减法式半开区间检查；必须在 memcpy/memset 前拒绝越界；不把硬编码 RAM 地址写成最终安全地址。
- 影响：P2/P6 实现前，不能把新 U-Boot 的 TFTP/HTTP 上传或 bootelf 任意 ELF 镜像加载标记为安全可用。

## D-011：按 PA-220 实际 Cache API 语义区分数据同步与代码 Cache 维护

- 日期：2026-11-18
- 决策：PA-220 的 `flush_cache()` 视为全局同步并失效 I/D-cache 的操作；`flush_dcache_range()` 视为执行 `syncw` 的写入完成同步；`invalidate_dcache_range()` 当前为空实现。不得按函数名或其他 MIPS 平台实现推断其语义。
- 理由：固定 PA-220 `arch/mips/cpu/octeon/cpu.c` 与 `cvmx-asm.h` 已确认实际指令和宏定义；`flush_cache(start,size)` 忽略地址/长度参数。
- 影响：TFTP/HTTP payload 完成同步与 ELF/bootm 代码装载后的 I/D-cache 处理必须分别设计；不应对每个网络 chunk 调用全局 `flush_cache()`。任何后续优化必须保留可审查的同步/指令 Cache 一致性保证。


## D-012：P5 第一版 Web 服务采用显式前台只读生命周期

- 日期：2026-11-20
- 决策：PA-220 第一版 Web 仅由用户在 CLI 显式执行 `pa220 web` 启动；服务前台运行，Ctrl-C 退出并统一清理网络/TCP 状态。首版不自动进入 Web、不接管 autoboot、不后台常驻。
- 理由：PA-220 U-Boot 2013.07 的 `NetLoop()` 是阻塞式协议状态机，UDP/ARP handler 与 timeout callback 为单例全局状态；不能直接复用 uBootKit 2016 的 failsafe/TCP 生命周期。
- 影响：P5 必须单独实现 TCP 接收分派和服务轮询/cleanup；Web 与 DHCP/Ping/TFTP 等网络命令按串行使用，不并行抢占 NetLoop。首版仅允许 GET/HEAD 和经过审查的只读 handler；不提供命令执行、环境/存储/CPLD 写入、上传、安装或重启。
- 状态：架构约束持续有效；实现及验收状态由 D-013 和 `reports/pa220/P5-2C/ACCEPTANCE.md` 更新。P5-2C 已完成只读 Web 的 Host/目标构建/RAM 实机 HTTP 验收。


## D-013：P5-2C 实机验收边界与 P6 上传安全门

- 日期：2026-11-23
- 决策：P5-2C 的云端构建、Host Harness 和 PA-220 RAM 启动后的 HTTP/TCP 实机测试均已通过；正式证据见 `reports/pa220/P5-2C/ACCEPTANCE.md`。
- 证据限定：本轮没有原始 UART 录制，归档的 `pa220-serial.log` 是明确标注的会话重建件；abort 流程是 FIN（无 HTTP payload）→ HTTP 400 → RST+ACK，随后新连接 GET 获得 200，不得描述为 RST 中断部分 HTTP 请求。
- 决策：P5 第一版仍保持显式前台、单连接、单请求、只读 GET/HEAD 服务；不得增加任意命令执行、环境写入、CPLD/存储写入、上传、安装或重启。
- 决策：任何 TFTP/HTTP 文件接收或 ELF PT_LOAD/section 写入之前，必须先实现并验证统一 `octeon_load_range_check(uint64_t addr, uint64_t len)`，唯一权威范围来自运行时 `__tmp_load` named-block descriptor；验证器通过前接收功能保持 BLOCKED。
- 影响：下一工作单元先完成 validator 设计、Host 边界测试、OCTEON 目标编译/最终链接和只读运行时 descriptor 核对；通过后再进入 P6 RAM-only 接收。任何持久化写入仍属于独立高风险节点并需用户明确授权。
- 状态：P5-2C ACCEPTED；P6 validator prerequisite NOT YET IMPLEMENTED/ACCEPTED。


## D-014：统一 RAM validator 的 descriptor 快照与保留区证明

- 日期：2026-11-24
- 决策：生产 validator 只允许当前 cvmx_bootmem_find_named_block("__tmp_load") descriptor 指定的物理半开区间；每次调用立即复制 static descriptor 的字段，并连续读取两次确认 base/size/name 未变化。
- 理由：固定源码的 __cvmx_bootmem_find_named_block_flags() 返回函数内部 static descriptor，API 明确非 re-entrant；底层 named-block 查找锁在该函数复制字段前已释放，不能保存返回指针或声称它是原始 named-block 表条目。
- 保留区证明：board_octeon.c 将 U-Boot 的 bi_uboot_ram_addr/bi_uboot_ram_used_size 以 __uboot_code_data named block 再次登记；该 reservation 覆盖代码/data、malloc、stack、bd、gd 和 boot parameters。validator 要求该 named block 与 gd->bd 精确一致，并排除低 1 MiB、Linux reserved、FDT、exception、bootloader environment 等已知 named blocks。
- 地址策略：bootmem descriptor 使用 physical base；输入统一规范化 physical/identity、KSEG0/KSEG1、XKPHYS CCA aliases。拒绝不支持的地址域、KSEG 跨段、XKPHYS 保留位、零长度、加法溢出及半开区间越界。
- 并发前提：当前 U-Boot 前台单核命令模型下，次级核心停留在 idle loop，不存在并发 bootmem writer；若引入异步/多核 bootmem 修改，必须提供锁保护的原子 descriptor snapshot，不得继续依赖当前双读假设。
- 状态：生产 validator 已实现；Host 32 scenarios / 121 assertions / 0 failures（普通 GCC、ASan/UBSan）；OCTEON 目标构建待 Actions。TFTP/HTTP/ELF 写入调用点尚未接入，继续 BLOCKED。


## D-015：P6 首个 RAM-only 接收路径与当前门控（2026-11-24）

- 决策：P6 首个真实接收路径固定为 PA-220 原生 TFTP GET/RRQ；不改为 HTTP upload。
- 决策：P4-2 validator/TFTP DATA guard 的 Host 和 OCTEON 构建通过，不自动授权任何实际接收。实际 GET 必须等待 live `__tmp_load` descriptor/reserved-block 只读预检、完整文件 reservation/最大长度/校验/格式识别/失败有效状态管理及用户明确确认。
- 决策：TFTP Server/WRQ、PUT、HTTP upload、ELF PT_LOAD/section 写入分开验收；HTTP 保持只读。
- 证据：Actions #45346000355、#45374041373、#45375848020；最新 P4-2 验证提交 `20acf9790b6ee15ed758db7006eaee69af0f2bf2`；P6-0 审查报告 `reports/pa220/P6-0-SOURCE-REVIEW.md`。
- 状态：P6 设计/预检准备；live descriptor 与实际接收 NOT RUN。所有持久化写入继续禁止。

## D-016：首个 TFTP GET 测试向量（设计，不代表已执行）

- 决策：首个测试文件采用 4,096-byte ASCII 数据，由重复字符串 `PA220-P6-TFTP-GET-TEST\\n` 截断生成；预期 CRC32 `e32b0c57`、SHA-256 `dac1fcd877c5ef356b2cdd44f6202f154a2d393cd458975b521ef6cfc05b8356`。
- 目标 block size 为 512 bytes；确认协商值后，预期 8 个完整 DATA block 加 1 个零长度终止 block。
- 目标地址必须由 live `__tmp_load` descriptor 推导并验证完整半开区间；不使用历史固定地址作为安全依据。
- 状态：测试向量仅完成设计，未传输。


## D-017：按实际风险安排必要的实机测试

- 日期：2026-11-25
- 决策：不机械沿用早期交接提示中的 blanket 禁止语句；根据当前实现、设备状态和测试目的选择最小风险的只读或 RAM-only 实机测试。用户已授权在项目推进确有需要时安排测试，每轮结束后设备断电。
- 执行要求：先完成对应的软件 Host/目标验证；每轮测试明确命令、预期结果、停止条件和证据采集方式；完成一轮后断电。
- 持久化写入、环境保存、EEPROM/CPLD 修改、flash 擦写/刷写等破坏性操作不属于常规测试授权。确有必要时必须单独说明具体对象、风险和回滚方案，并取得针对该操作的明确同意。
- 影响：只读 descriptor 预检和满足软件门后的 RAM-only TFTP GET 可按项目进度主动安排，不必因旧提示词要求“设备断电”而无限期推迟。

## D-018：PA-220 Web UI 采用 uBootKit Argon 风格作为最终视觉目标

- 日期：2026-11-25
- 决策：PA-220 最终 Web UI 的视觉语言、导航结构和响应式体验以 uBootKit Argon 风格为参考；详细规范见 `WEB-UI-DESIGN.md`。
- 适配原则：只复用视觉/交互模式，不复制 IPQ 专属实现和危险业务权限。PA-220 的 Web 初版保持只读；命令执行、环境持久化修改、升级/刷写、重启等不因参考页面存在而开放。
- 影响：HTTP/TCP 协议服务验收与完整 Web UI 验收分开记录；最终项目交付必须包含实际页面，而不只是 API。


## D-019：TFTP GET 开始前失效旧接收元数据

- 日期：2026-11-25
- 决策：TFTP GET/RRQ 在发送请求前，必须先使旧 `filesize` 与 `fileaddr` 同时失效；两项删除独立尝试，任一删除失败或最终仍有变量存在即拒绝 GET。
- 理由：后续 DATA/超时/越界失败可能留下部分新数据；旧元数据若残留，会将部分新数据误认为上一轮完整有效文件。
- 实现：固定源码 `setenv(name, NULL)` 对不存在变量也返回非零，故必须先 `getenv()` 判断存在；不调用 `saveenv`。
- 影响：只作用于 `TftpStart()` 的 GET 分支；PUT 与 `TftpStartServer()` 的 WRQ 行为不变。成功接收仍由正常成功路径发布新元数据。
- 状态：P6-1A 软件验收通过（Host GCC、ASan/UBSan、补丁生成器重复运行、OCTEON TFTP object、N32 relocatable link、完整 U-Boot final link）；证据见 `reports/pa220/P6-1A/ACCEPTANCE.md` 与 Actions #45588666611。不授权真实文件接收。

## D-020：P6-1B 完整文件 reservation 与 GET 失败状态（2026-11-25）

- 决策：TFTP GET/RRQ 在发送前对最大文件完整区间做一次 reservation；默认上限 32 MiB，由 CONFIG_PA220_TFTP_MAX_FILE_SIZE 配置。reservation 使用 P4-2 validator，不能只逐 DATA block 临时验证。
- 决策：每个 DATA block 必须按连续 offset 接收，长度不得超过 reservation 剩余空间；写入后累计总长度再次 checked，完成时核对 NetBootFileXferSize、累计字节数和服务器 tsize。
- 决策：接收失败状态显式区分 IDLE/ACTIVE/COMPLETE/FAILED。超时、TFTP ERROR、ICMP、越界/乱序、超长、目标写入失败、首块错误、tsize/总长度不匹配以及 do_tftpb 返回时的中断均使部分结果失效并清零长度。
- 决策：通过 do_tftpb() 的 GET-only abort hook 处理 Ctrl-C/NetLoop 非成功返回；不改 TFTP PUT/WRQ 行为，不调用 saveenv。
- 证据：Host 14 cases / 26 assertions / 0 failures（GCC、ASan/UBSan）；Cavium SDK 5.1.0 OCTEON object、N32 relocatable link、完整 U-Boot final link PASS；Actions #45595798808。
- 状态：P6-1B SOFTWARE ACCEPTED；不授权真实 TFTP GET。下一步 P6-1C 校验和/格式识别，之后 P6-A live descriptor 只读预检。

## D-021：P6-B 首个真实 TFTP GET 成功路径与修正后的测试向量

- 日期：2026-11-27
- 首个真实 GET 使用 4096-byte 可识别 legacy uImage header + inert ASCII payload；字段采用 Linux/MIPS/RAMDisk/none，避免使用会被 P6-1C 正确拒绝的 invalid/unsupported header。
- 固定向量：`ih_size=4032`，`ih_dcrc=705c16e0`，`ih_hcrc=b1aa12e3`；全文件 CRC32 `9e4df6c8`；SHA-256 `83b1bb6b9c006c9d38c6915a985895bfeffd41f24d969aae1b74365041028082`。生成器：`tools/pa220/make-p6-get-fixture.py`。
- 实机接收 4096 bytes；设备 `filesize=0x1000`、`fileaddr=0x20000000`，识别 `legacy-uImage`；主机与设备 SHA-256 一致；live descriptor 未改变。
- 出现一次 `rgmii rx` transient/drop warning，随后传输完成。无 pcap，不推断 block size 或 DATA block 数量。
- 状态：P6-B PARTIAL — initial success path accepted；边界拒绝及中断/超时失败清理仍待验收。未执行 loader、`saveenv` 或持久化写入。
- 本决策取代 D-016 的无效测试向量；D-016 保留为历史设计记录，不再作为测试文件规范。

## D-022：存储分区表同时兼容 DOS/MBR 与 GPT

- 日期：2026-11-27
- 决策：PA-220 U-BootKit 后续的介质识别、分区枚举、镜像布局分析和 dry-run 目标映射必须同时支持 DOS/MBR（含 extended/EBR logical partitions）与 GPT（含 Protective MBR、主/备 Header 和 Entry Array 校验）。
- 理由：PA-220 当前实机 eMMC 已确认使用 DOS/MBR；源码同时启用 DOS 与 EFI/GPT 分区支持。未来设备或镜像可能使用 GPT，不能把当前设备布局当作全局假设。
- 实施要求：按实际介质内容自动识别；统一输出 source format、分区索引、起始 LBA、扇区数、type/GUID、name、attributes 和可用 UUID。MBR 必须验证 EBR 链与 extended container 边界；GPT 必须验证 CRC、LBA 边界和主备结构一致性。Hybrid MBR、签名冲突、损坏或不一致必须 fail closed 并报告，不修复、不写入。
- 验证要求：MBR 与 GPT 各自建立独立 host fixture；GPT 测试覆盖主备一致、CRC 错误、越界、重叠和不一致，MBR 测试覆盖 primary、extended/EBR、循环链和越界。真实 PA-220 MBR 证据不替代 GPT 测试。
- 影响：当前 PA-220 eMMC 仍按已验证的 DOS/MBR 解释；所有后续通用分区代码与文档必须保留两种格式兼容。

## D-023：保留原机 eMMC 启动路径，安装目标必须由用户显式选择

- 日期：2026-11-28
- 决策：PA-220 U-BootKit 不沿用原作者自动重分区并批量刷入 OpenWrt 的安装策略。默认保留现有 eMMC 分区表和分区内容；不自动创建、删除、移动、格式化或重建分区。
- 已核实的原机启动设计：固定 PA-220 源码 u-boot/include/configs/octeon_pa220.h 的 CONFIG_BOOTCOMMAND 从 mmc 0:1 加载 /vmlinux.oct3-mp，失败时回退 /vmlinux.oct3-mp.bak，再执行 bootoctlinux 0x21000000 numcores=4 endbootargs；配置注释说明 root 位于 mmc 0:2，由 kernel command line 指定。该配置证明原作者预期的现有 eMMC 启动路径，但仍须通过 RAM-only 实机启动验证当前系统兼容性。
- 已核实的 SPI 启动链：原机 16 MiB SPI 备份的 Pre-U-Boot、Stage 2、NOR bootloader 及 CRC 证据见 reports/pa220/P7-2/SPI-IMAGE-ANALYSIS.md。保留前级 SPI 启动链、由 Stage 3 从 eMMC 启动原系统，是目标架构；SPI 备份本身不证明 eMMC 内容或 Linux 启动兼容性。
- 安装模型：经过审核的 manifest 只定义受支持的镜像组件、格式、板型、容量和允许的分区类型/角色；目标分区编号由用户显式选择。dry-run 必须逐项显示组件、来源范围、所选分区编号、LBA/容量和拒绝原因。不得按分区序号、MBR type 0x83、文件名或 FIT image name 自动猜测目标。
- 如果某个组件需要新建分区、扩大分区或重排分区，当前安装流程直接拒绝；不得悄悄转换为自动分区。未来若确需改变分区表，必须作为独立设计与授权阶段，不属于当前 P7。
- 原机启动与 OpenWrt 安装是独立工作流。保留原机默认启动命令和现有 eMMC 数据；任何 OpenWrt 安装都必须先确保存在可回退的原系统启动路径，并在用户明确选择的目标分区上执行。
- 持续约束：eMMC 写入、SPI 擦写、环境持久化（saveenv 会写 SPI 的 0xe00000 / 0xe10000）仍需单独授权。P7 仅实现只读分析与 dry-run。

## D-024：GitHub Actions 与本地 Debian 的执行边界

- 日期：2026-11-28
- 决策：当前 GitHub 集成可读取/修改仓库、提交文件并读取 Actions 结果；Actions 默认在 GitHub 托管 runner 执行。它不会自动取得用户本地 Debian 的 shell、文件系统或设备访问权限。
- 若后续需要在本地 Debian 对完整 eMMC 镜像做大规模离线分析，可按需将 Debian 注册为 GitHub Actions self-hosted runner。部署的是受限 runner agent，不是把整台 Debian 主机上传到 GitHub，也不是开放 SSH/远程 shell。
- 部署前必须先设计隔离：专用低权限账户、专用工作目录、限制 runner 标签和仓库范围、不挂载真实块设备、不提供 SPI/eMMC 写权限、不在 workflow 中暴露个人凭据；大镜像只读处理，报告/哈希/必要切片作为 Actions artifact 归档。
- 当前 P7-3B 使用托管 runner 与仓库内 sparse fixtures 即可，不需要部署 Debian runner，也不要求上传 29.6 GB eMMC 镜像。只有当离线证据不足以回答具体问题时再启用该路径。


## D-025：按 live 文件系统标签确定原机 eMMC 根分区（2026-11-28）

- 实机只读超级块检查确认 p2 标签为 `sysroot0`，p3 标签为 `sysroot1`；p3 的 `/etc/fstab` 将 `LABEL=sysroot1` 指定为根文件系统。因此当前 PAN 10.2.11 根分区是 `mmc 0:3`，不能沿用旧板级注释中“root on p2”的推断。
- 实机在 `mmc 0:3 /boot/vmlinux-3.10.87-oct3-mp` 找到 10,387,920-byte ELF64 big-endian MIPS kernel。旧 `CONFIG_BOOTCOMMAND` 从 p1 根目录加载 `/vmlinux.oct3-mp` 和 `.bak` 均失败；该失败没有启动内核。
- `pa220 install dry-run 0` live 输出符合预期：DOS/MBR READ_ONLY，`NO_APPROVED_MANIFEST`、`UNMAPPED`、`actions=NONE`。
- 后续启动必须基于 live label、真实 kernel path 和经核实的 kernel command line；不修改分区表，不自动重分区。内核默认命令行/根选择尚未确认，故尚不宣称原系统已成功启动。
- 证据：`reports/pa220/P7-3/P7-3B-DEVICE-ACCEPTANCE.md`。


## D-026：PAN-OS 3.10.87 bootinfo ABI 兼容层

- 日期：2026-11-28
- 决策：保留 SDK 5.1.0 的通用 `cvmx_bootinfo_t` 内存结构，不全局改变头文件或所有调用方；仅在向 PAN-OS 3.10.87 Linux 交接时，序列化一份独立的 312-byte kernel-visible bootinfo。
- 布局：generic prefix 0..151；PAN extension 152..175；FDT pointer 176；128-byte ext_core_mask 184..311。extension 暂按 profile=0、physical cpuid、UART0、board name PA-220 填充；字段名为基于原内核读取行为的推断，必须经 RAM-only 实机验证。
- ext_core_mask 从已验证的 legacy core_mask 重建，避免 SDK 高位残留；Linux image 的 hplug allocation 与 normal heap-adjacent reservation 均必须预留完整 312 bytes。
- 该兼容层只用于 RAM handoff，不改变 SPI/eMMC，不执行 saveenv。实机通过前不得将 P7-3B 标记为完成。
- 构建证据：Actions #46134874478，image SHA-256 `318c319b824603ee3080ab12687e940ec317c9216566b1986ea8a9bde9048d1d`；报告 `reports/pa220/P7-4/PAN-KERNEL-BOOTINFO-ABI-RECONCILIATION.md`。


## D-027：PAN-OS 用户空间启动停滞列为竣工后遗留项

- 日期：2026-11-28
- 现象：从 eMMC p3 加载原机 Linux 3.10.87-oct3-mp 后，设备进入 PAN-OS 启动流程，但串口在 9600 baud 下停留于 `PA-HDF login:` 超过一小时，未转为型号登录提示符。启动日志还出现 `/sbin/cgroups_setup` Python `TypeError: 'NoneType' object is not subscriptable`。
- 判断：当前证据只能确认 PAN-OS 用户空间初始化未完成，不能确认 cgroups 异常就是根因。该问题不影响 U-BootKit 其他独立功能继续开发，但原机 PAN-OS 完整启动/端到端兼容验收保持 NOT ACCEPTED。
- 决策：不因此暂停 P7 其余工作；将该问题登记为竣工后专项诊断项。竣工后使用 RAM-only 启动和只读 rootfs 检查 init、cgroups 与服务依赖。
- 边界：不写 SPI/eMMC、不调用 `saveenv`、不修改原机文件系统；只有当该问题被证明阻断当前某个具体验收项时，才提前切回处理。


## D-028：暂停原厂 PAN-OS 启动测试，优先完成 U-BootKit（2026-11-29）

- 用户决定：从本决策起，PA-220 U-BootKit 主体项目完成前，不再主动启动原厂 PAN-OS，也不为验证 PAN-OS 登录、服务或原机内核兼容性而执行 Linux handoff。
- 理由：最近一次 PAN-OS 启动后出现 configd 重启耗尽并自动重启；随后设备的 Kingfisher RAM 回退入口曾不可用。PAN-OS 启动期间可能发生的持久化写入尚未被完整审计，二者因果关系未证实，但在缺少可控方法前不再承担该风险。
- 处理方式：PAN-OS 完整启动、原机 Linux ABI/FDT/USB/MMC handoff 和用户空间修复均列为项目竣工后的可选附加项，不作为 P7 或 U-BootKit 主体的阻塞验收门。
- 当前允许：在 Kingfisher/OEM U-Boot 环境下进行已批准的只读检查；通过 TFTP 将自编译 Stage3 加载到 RAM 并执行；在自编译 U-Boot 下进行已批准的 RAM-only、网络、只读存储 inventory、Host/目标构建和 Web UI 验证。
- 当前禁止：为了测试 PAN-OS 而执行 `bootoctlinux`、`run bootcmd` 或其他原厂 Linux 启动路径；任何 SPI/eMMC 持久化写入、擦除、`saveenv` 仍须单独取得明确授权。
- 设备恢复 Kingfisher 的实际原因尚未证实；不得将 PAN-OS 启动写入描述为已确认根因。
- 本决策优先于此前文档中要求通过原机 Linux 启动来关闭 P7-3B/P7-4 的旧步骤。

## D-029：默认进入 U-Boot 后自动提供 MGT DHCP 维护服务（2026-11-29）

- 用户明确要求：最终 U-Boot 正常进入后，PA-220 自动启动 DHCP Server，维护电脑仅需设置为自动获取地址并连接 MGT 网口即可获得地址；不得要求用户先在串口输入 `pa220 web dhcpd`。
- 默认维护网段优先采用原机默认候选 `192.168.1.0/24`，PA-220 服务地址候选 `192.168.1.1`，电脑地址池候选 `192.168.1.100-192.168.1.107`。这些值应作为可审查的默认配置，不得硬编码为不可变地址；启动时必须校验子网、网络/广播地址、服务地址与地址池不冲突。当前 DHCP 实现已支持从运行时 `ipaddr/netmask` 计算地址池，并在变量缺失时使用 `192.168.1.1/24` fallback。
- 已有 2026-11-29 实机证据：PA-220 MGT `octrgmii0`（MAC `08:30:6b:e1:be:08`）成功完成 DORA；Offer/ACK 分配 `192.168.1.100`，服务器地址 `192.168.1.1`；PC 获得租约且浏览器 Web 页面可访问。抓包 frame 2 Discover、frame 3 Offer、frame 4 Request、frame 5 ACK。此证据验收的是显式启动 DHCP 服务路径，不等于上电自动启动已实现。
- 自动启动实现不得简单把当前前台 `pa220 web dhcpd` 作为 `preboot` 或默认命令执行，因为现有服务循环阻塞且会占用串口 CLI。必须设计可持续处理 MGT RX/TX、DHCP、HTTP，同时保留串口 CLI 输入与命令执行的协作式维护事件循环；不得在串口无输入时停止处理网络，也不得让网络服务阻塞 CLI。
- 实施前审计固定源码 U-Boot 2013.07 的 main loop、readline/console polling、NetReceive/eth_rx 所有权和 Ctrl-C/命令退出语义；实现自动维护服务生命周期、明确启动失败回退到正常 CLI 的行为，并提供显式服务状态/停止/重启命令（停止后仍可通过串口恢复）。不得调用 `saveenv`，不得要求持久化环境修改。
- Host 验证覆盖自动启动/失败回退、串口输入与网络收包并发调度、DHCP DORA、HTTP 请求、服务停止/恢复、重复初始化/清理、错误接口 fail-closed；Cavium SDK 目标对象、N32 link、完整 U-Boot build 后，使用 RAM-only 实机验收冷启动自动发放租约、Web 可用、CLI 仍可操作及断开/重连电脑重新获取地址。
- 状态：需求已确认；现有显式 DHCP Server 的 Host/目标构建及 DORA/Web 实机成功路径已有证据；**自动启动与 CLI 并行调度尚未实现/验收**。该项作为 P4-7 独立工作单元，不得提前标记 P4 全部完成。


## D-030：uBootEnter 兼容的网络中断恢复入口（2026-11-29）

- 用户新增要求：PA-220 U-BootKit 必须具备 [chenxin527/uBootEnter](https://github.com/chenxin527/uBootEnter) 所提供的免按 Reset 键、通过网络中断 autoboot 并进入 Web 维护/恢复界面的能力。
- 协议已从 README 与 `uBootEnter.py` 核实：Ethernet/IPv4 broadcast，UDP dst port 37541，payload `UBOOT:ABORT`；回复 UDP dst port 37540，payload `UBOOT:ABORTED`；PC 工具约每 300 ms 重发并轮询 `/version`。
- 实施位置为 P9-1，排在 P4-7、P4/P5 维护网络验收及 P6/P7 主体功能闭环之后、P11 发布之前。详细计划见 `reports/pa220/P9-1/UBOOTENTER-COMPATIBLE-RECOVERY-PLAN.md`。不得打断当前 P4-7 主线。
- PA-220 只实现协议兼容，复用旧 NetLoop/UDP 能力与经验证的 MGT `octrgmii0`；不移植 IPQ 网络驱动、uBootKit `net_abort.c` 或 HTTPD。与 P4-7 统一协调 Ethernet RX、UDP/timeout handler 和网络缓冲区所有权。
- 触发只取消 autoboot 并进入本机维护入口；不开放远程任意 CLI/hush/webterm/HTTP 命令执行或未授权持久化操作。原协议无认证，必须限制 MGT 接口和短时 autoboot 窗口，并提供启用/关闭策略、日志和回退。
- 状态：纳入路线图；未实现、未构建、未实机验收。

## D-031：识别 eMMC 状态并由用户选择处理及安装方式（2026-11-29）

- 用户明确要求：最终 U-Boot 应识别并展示 eMMC 状态，让用户选择处理方式、安装方式和适用的目标；不能根据分区号、文件名或镜像格式擅自选择或改写现有系统。
- 状态展示至少应区分设备是否存在及可读、身份/容量、可取得的健康信息、分区表格式与有效性、分区范围及已确认的文件系统/内容线索。读不到或无法证明的字段必须显示 UNKNOWN/错误，不得猜测健康、空闲空间或系统角色；DOS/MBR 与 GPT 均须支持。
- 交互先盘点与诊断，再列出当前有依据且可行的方式、风险与未满足条件，由用户明确选择；至少保留取消/不写入路径。可以讨论保留原系统、使用已有目标分区或其他独立设计的安装方式，但不代表这些方式目前已经实现、适用于任意镜像或获得写入授权。
- 默认保留现有分区表和数据。现阶段的 P7 为只读盘点与 manifest-gated dry-run；没有 approved manifest，生产结果仍为 `NO_APPROVED_MANIFEST`、`UNMAPPED`、`actions=NONE`。用户明确选择不替代镜像及目标校验、备份/恢复设计、权限与对**具体持久化操作**的单独授权；分区重建/格式化属于更高风险的独立设计，不得在安装中隐式进行。
- 最终在串口和 Web 上的呈现/操作路径及具体安装方式仍须按 P7/P8 的设计与验收闭环，不能把候选 UI 或 dry-run 当成写入已交付。当前 P4-7 保持优先，D-028 PAN-OS 启动暂停和持久化边界不变。

## D-032：先完成后完美的竣工优先策略（2026-11-30）

- 用户指示：项目须尽快完成；不影响推进的问题可在竣工后回头处理。据此调整执行顺序：以 [COMPLETION-PLAN.md](COMPLETION-PLAN.md) 的竣工定义与关键路径为准，不再要求每个节点全部验收项关闭后才推进后续节点。
- 列入延后清单（竣工后处理）的项：ping 超时/ARP pending 失败路径加固、TFTP PUT 源范围加固实现、非 MGT 隔离/POW 独占/串口时延上界证明、未复现偶发 HTTP 超时根因、P8/P10 设备写入执行、PAN-OS 用户空间停滞（D-027）。每项在矩阵中标注 `延后（D-032）` 并保留现有证据链接。
- 竣工仍必须完成：P9-1 实现与实机验收、P5-3 浏览器实机验收、P4-7 成功路径回归、矩阵全行有结论、P11 发布报告与产物。
- 本决策不放宽任何安全边界：RAM-only、无 saveenv、无持久化写入、不开放远程 CLI、D-028 启动暂停、证据分层记录均为硬约束，不属于可延后的"完美项"。

## D-033：竣工产物性质与界面/安装范围修正（2026-11-30）

- 用户四点补充：①竣工最终产物要写入 SPI flash，不能停留在 RAM-only；②`saveenv`/持久化写入只是阶段性安全边界而非永久禁令，目标是正常可烧录、正常可用的 U-Boot；③Web 界面须与 uBootKit 界面相同，需研究其参考仓库的源码设计；④不直接套用原作者 eMMC 重分区方案，竣工产物须让用户在页面中选择是否重新分区、分区大小、不重分区时的安装位置等完整功能，且不重分区时能从正确分区引导系统。
- 据此修正 [COMPLETION-PLAN.md](COMPLETION-PLAN.md)：P8/P10/SPI 写入/saveenv 开放由"延后"改为竣工关键路径（K5–K8），每次具体破坏性操作执行前仍逐项公布对象/范围/备份/恢复并经用户确认。
- Web UI 以 uBootKit 固定基线 `chenxin527/uboot-qsdk12.5-build@9ce315735ac88fd0a7c7697bc527a8616ed0a972` 的 fsdata 资产为同款移植来源（GPL-2.0），服务端须支持 gzip 静态资源与多分段响应；研究与方案见 [UI-PARITY-SOURCE-STUDY.md](ui-reference/UI-PARITY-SOURCE-STUDY.md)。视觉同款不等于开放未审查写端点：webterm/exec、env set/reset、mac set、reboot、backup 写入等仍按独立阶段审查启用，对应 UI 项显示为禁用/未开放。
- eMMC 安装 UX 为 P8 竣工范围：解析/dry-run/manifest 确认流 + 用户选项（重分区与否、分区大小、安装位置）+ 不重分区时的正确分区引导；执行需逐项授权。
- 状态：计划已更新；K1（P9-1）进行中。

## D-034：uBootKit continue 契约移植与默认安装位置（2026-11-30）

- 以 uBootKit 固定基线 `u-boot-2016/failsafe/modules/upgrade.c@9ce31573`（GPL-2.0，MediaTek 原件 + chenxin527 修改）为 /result 契约来源：`POST /result` 返回 `application/json`，成功体 `{"status":"success","info":{"reboot":<bool>}}`，失败体 `{"status":"fail","info":{"type":...}}`；`auto_reboot` 字段仅在接受字面值 `"true"` 时置位。PA-220 K5 dry-run 在 info 内追加计划字段（target_partition/required_sectors/repartition 等）且恒 `reboot:false`——信息超集、决策字段语义不变。
- 冻结的 uBootKit `main.js`（SHA-256 固定）`continue(false)` 流程仅提交 `auto_reboot` 一个字段，不含 target/mode/sizes；据此 PA-220 后端将**缺省 target 视为默认固件分区 2**（P7-3A 实况 0x83、8000064 sectors），dry-run 计划中显式回显 `target_partition:2`，不隐式执行任何写入。mode 缺省为 existing；sizes 仅在 mode=repartition 时解析。
- firmware.html 按 `main.js` `cacheElements()` 的 DOM id 契约补齐 K5 区块：`resultSuccess`/`result-success-info`（continue 成功展示 + `flashing.msg.continue` 提示）、`continueBtn`（common.update）/`updateRebootBtn`（common.update_reboot，默认隐藏）。main.js 自身按 `appInit('firmware')` 整体重渲染上传页 DOM，静态区块为同款形状后备。
- 测试基建：`tests/host/http_lifecycle/include/mmc.h` 为宿主 shim（no-op stub），使 cmd_pa220_web.c 的设备侧存储扫描分支在裸编译（无 PA220_WEB_HOST_TEST）下可编译可链接——延续 K4 "shim 头 + 自包含设备分支" 的 harness 模式；行为级验证仍走 test_upload.c 的 `PA220_WEB_HOST_TEST` fixture。cli-hooks 沿用 K4 裸编译 cmd（不加 `-DPA220_WEB_HOST_TEST`）。

## D-035：SPI 写入开放与 K7 会话 B 执行框架（2026-12-01，用户授权）

- 用户授权：SPI 写入开放（"spi 的写入开放即可"），要求参照仓库内 SPI 全量备份证据
  （reports/pa220/P7-2/SPI-IMAGE-ANALYSIS.md，P7-2A）与原作者文档（已逐字入库
  doc/pa220/k7-reference/，GPL-2.0）。完成后进行构建产物写入 flash 的设备会话 B。
- **写入目标区 = 0x250000（PA 板头注释的 custom U-Boot 区）**，不写 0x0-0x7ffff
  （PA stage）与 0x100000（原厂 U-Boot）——原厂启动链与恢复路径（RECOVERY.md：
  自制 U-Boot 损坏时 PA 原厂 U-Boot 以 9600 波特接管）自始保留。
- **与原作者文档的唯一偏差**：擦写窗口由 0x14c000 扩至 **0x170000
  （0x250000..0x3C0000）**——本项目 product BIN 1,503,016B 超出原 1,355,776B 窗口；
  P7-2A 证明 0x250000..0xe00000 在原机备份中全为 0xFF（env 区 0xe00000/0xe10000
  不受影响）。该偏差为逐项公布项。
- 硬门（沿用原作者程序）：RAM-boot 本项目 U-Boot 后 `cpld read d` 必须
  `Reg d = 0x31`（normal chip），否则停止；永不 `cpld write`；failsafe SPI 芯片
  不写；备份（SPI 16MB + eMMC 全盘，RAM Linux ssh cat，双端 SHA-256）先于任何写入；
  写后 `sf read` + `cmp.b` 读回比对，失败不得断电（重跑 erase/write）。
- 烧写产物 = **product BIN**（autoboot 窗口构建），当前为 run 46544494831
  sha `9007727022e6c4b214f3661173964ec2c77c88e3f9490ef3df5b263c709a8b91`
  （1,503,016B）；RAM test BIN（2d1b9bcf…）仅用于 RAM 会话，不入 flash。
  **【勘误 2026-12-01（K7 修正 3 取证定案）】两 sha 标签在 K5 记录中写反：
  权威值（CI annotations，check-run 142291514208，477f658a 版工作流
  line150=full 步打 "RAM test BIN"、line194=product 步打 "PRODUCT BIN"）
  为 **product BIN = 2d1b9bcf6cbd55751c242c86af31952c214be6a8bde7fe14b4f05cc837f7f68a
  （1,506,184B = 0x16FB88）——入 flash 的就是它**；90077270…（1,503,016B=
  0x16EF28）实为 RAM test BIN（无 CONFIG_BOOTDELAY，abortboot 路径被链接器
  丢弃，故比 product 小 0xC60）。K7 会话 B 手册因此按 0x16EF28 截断烧写
  product BIN → Stage2 dcrc 失配判 corrupted（修正 3 根因）；重烧按
  reports/pa220/K7/IMPLEMENTATION.md "修复方案（最终版）" 以 0x16FB88 执行。
- Web 备份功能（SPI 全量/分区、eMMC 全量/分区下载）可行性已确认（只读、uBootKit
  backup 页同款移植路径），作为独立云端里程碑在 K8 会话 C 前交付；会话 B 的备份
  仍按原作者文档的 RAM Linux 方法执行（已验证、当天可完成）。
- 状态：K7 会话 B 执行手册已入库（reports/pa220/K7/IMPLEMENTATION.md）；等待
  用户设备时间逐项执行。
  **【更新 2026-12-01】修正 3 CLOSED**：0x250000..0x3C0000 窗口内 product
  BIN（2d1b9bcf…，0x16FB88 全长）重烧成功；PA Stage2 判 valid（size
  1506184）并从 0x250000 引导本项目 U-Boot（flash 形态首启成功，product
  特性全数在场）。证据 reports/pa220/K7/evidence/B3B4-flash-boot-success.md。
  待办：B4 浏览器 /version、B5 saveenv 持久化（顺带消除 SPI env bad CRC）、
  B6 flash 形态 K6 核心项回归。
  **【终态 2026-12-01】K7 CLOSED（用户宣布"K7 完成"）**：B5 ✓（saveenv
  双冗余副本 `Valid environment: 2`、断电重启持久、bad CRC 警告消失）、
  B4/B6 ✓（/version D-034 schema 逐字段、/api/storage 7 条目=P7-3A，
  flash 形态与 RAM 形态功能等价）。证据
  reports/pa220/K7/evidence/B4B6-final-acceptance.md。开放观察项（非阻塞）：
  Stage2→stage3 交接 env bad CRC 待与 OEM 日志对比解释。下一步 K7.5
  （云端 Web 备份端点）→ K8 会话 C。
