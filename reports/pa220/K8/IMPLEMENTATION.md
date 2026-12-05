# K8 — eMMC 安装实测（会话 C）作战手册

状态：**K8 OPEN**（K7.5 已 CLOSED，见 reports/pa220/K7.5/IMPLEMENTATION.md §11）。
设备当前固件：K7.5 v3 product BIN（sha256 d7b1244f…，1,521,192B = 0x173628），
确认引导成功、/sysinfo 存储与分区卡正常、机壳配色认可、侧边栏含
Flash Backup / U-Boot Update / Reboot 三入口（2026-12-02 用户实测）。

本手册覆盖：会话 C 第 0 步（备份导出与比对 = A 线终端验收）、重启问题取证
（后置修复）、eMMC 安装实测主流程（逐项授权）。所有破坏性操作按
DECISIONS.md:274 逐项公布并经用户确认后才执行。

## 0. 会话 C 第 0 步 — SPI 全量导出与归档（只读，非破坏）

> **速度更新（2026-12-02）**：首次实测 16MiB 导出 3 分钟仅 14%（≈13KB/s）。
> 根因 = TCP core 单段在途 + 浏览器 delayed-ACK（~40ms/段）≈ 536B/40ms。
> 已在云端根治：TCP core 可靠发送槽扩为 8 深度突发环
> （TCP_CORE_INFLIGHT_MAX=8，MSS 上限 536→1460，web 层按窗口预算突发写入；
> host 全回归在突发核心上原样通过）。设备重烧 v4 构建后，16MiB 导出预期
> 从 ~3.5 小时降到 ~1-2 分钟（1460B×8 在途，40ms 最坏 ≈ 292KB/s，实测 LAN
> 更高）。export 期间浏览器标签页保持前台即可。

**比对语义更新（2026-12-02）**：用户既有的"到手备份"中间经历过恢复出厂设置，
env 区（0xe00000）内容必然 DIFF——这不是异常。第 0 步的**门 = 归档**：
本次导出即为 v3/v4 固件态的**新回滚基准**（替代 OEM 基线用于 K8 写入回滚）。
对旧基线的区域比对仅作信息性核查：

| 区域 | 与旧（到手）基线预期 |
|---|---|
| stage1 / stage1.5 / stage2 / uboot-oem | **SAME**（出厂设置与我们的烧录都不触碰；DIFF → 停，分析） |
| env 0xe00000+0x2000 | **DIFF 正常**（恢复出厂设置写入） |
| custom 0x250000+0x180000 | **DIFF 正常**（现在是我们 v3/v4 U-Boot，基线里是 OEM custom 内容） |

**目的**：① A 线（/backup 导出）设备侧终端验收；② 建立 v3 固件态的 SPI
快照存档（D-035"备份先于任何写入"硬门在 K8 开工前的落点）。

1. 浏览器 `/backup.html` → 目标分类 raw → `raw:spi` → full → 下载
   （文件名 `raw_spi_00000000_01000000.bin`，16 MiB，耗时数十秒）。
2. PC 侧比对（基线 = K7 拉取的 OEM 全量 dump，用户侧留存）：

```bash
python3 - <<'EOF'
old = open("k7-oem-spi-dump.bin", "rb").read()          # K7 基线 16MiB
new = open("raw_spi_00000000_01000000.bin", "rb").read() # 本次导出
rows = [("stage1",    0x000000, 0x001d80),
        ("stage1.5",  0x001d80, 0x00e280),
        ("stage2",    0x010000, 0x05f428),
        ("uboot-oem", 0x100000, 0x1400c8),
        ("env",       0xe00000, 0x002000)]
for name, off, ln in rows:
    print(name, "SAME" if old[off:off+ln] == new[off:off+ln] else "DIFF")
v3 = open("u-boot-octeon_pa220.bin", "rb").read()        # v3 CI 产物 1,521,192B
assert len(v3) == 0x173628
print("custom+ext", "SAME" if new[0x250000:0x250000+len(v3)] == v3 else "DIFF")
EOF
```

**通过判据（更新）**：stage1/stage1.5/stage2/uboot-oem 四区 SAME；env 与
custom 区 DIFF 按上表预期处理；custom+扩窗切片与本次烧录产物逐字节 SAME
（这是"导出=当前固件"的自洽校验）。导出文件即归档为 K8 回滚基准
（evidence/，命名 raw_spi_…_v4.bin + sha256）。

**✅ 门已达成并归档（2026-12-02，commit 7bf45760）**：用户已上传
`reports/pa220/K8/evidence/raw_spi_00000000_01000000.bin`（16,777,216B，
sha256 `bf69d8b58a811279b94446bb90a16ee6c8dc570cff48a79f14ba41d8dc3034df`）。
云端核验（离线逐字节）：

| 区域 @0x+0x | sha16 | 结论 |
|---|---|---|
| stage1 @0+0x1d80 | 9939aed2d5769838 | 基准（本 dump 即回滚基准） |
| stage1.5 @0x1d80+0xe280 | b481d9fbddd2e85f | 基准 |
| stage2 @0x10000+0x5f428 | 4295821202174945 | 基准 |
| uboot-oem @0x100000+0x1400c8 | 37f606a8be36a21c | 基准 |
| custom @0x250000+0x180000 | 4884842cefda9952 | **切片 [0x174928] == v5 产物 6945d76f… 逐字节一致**；尾隙 46,808B 全 FF |
| env @0xe00000+0x2000 | 395fce1bca8838fa | DIFF=出厂重置语义，符合预期 |

⇒ **custom 区 = v5（a2de3e7b 构建）已在设备上运行**；本 dump 即 K8 全部
eMMC/SPI 写入操作的回滚基准（stage1/stage1.5/stage2/uboot-oem 四区 + custom
v5 镜像 + env 快照），后续任何导出按此表比对。

**✅ 基线更新（2026-12-02，commit 0d4bb9e7）**：v7 烧录后第二次导出已归档
`raw_spi_00000000_01000000_V7.bin`（sha256
`f5741eae4109c8c73e13daae9de00a770262fb288dd5c17871993fc4b5c592cd`）。
与上一份 dump 逐区比对：stage1/stage1.5/stage2/uboot-oem **四区 SAME**
（指纹不变：9939aed2/b481d9fb/42958212/37f606a8）、env **SAME**
（395fce1b，期间无出厂重置）、custom **DIFF=预期**且切片 [0x174d48]
sha16=**a893dfbfc07263ca** == v7 主 annotation 逐字节一致、尾隙 45,752B
全 FF。⇒ **当前回滚基准 = V7 dump**（设备运行 v7/ea2e99a1）。
**谱系规则（教训入库）**：可烧 BIN = CI 主 annotation（pa220-p5-2c-octeon
工件/RAM-test 行），product annotation 是第二个、**不可烧**；v5=0x174928
由设备侧 dump 反向实证。

附：`smem:stage1/stage1.5/stage2/uboot-oem/custom/env` 六个分区导出各点一次，
顺带验收分区目标导出（文件名含基址/长度十六进制）。

## 1. 重启问题取证（后置修复，随会话 C 顺带）

现象：POST /reboot 返回 200 JSON（页面正常），设备不复位。
服务端已证实（host 测试 UBOOT 60/0）：响应先发、全部字节 ACK 后 FIN，
`tcp_core_close` 成功即调 `do_reset`。设备端 `do_reset`
（arch/mips/cpu/octeon/cpu.c）= 清 boot bus lookup + 写
`CVMX_RST_SOFT_RST`（CN7130 走 Octeon3 分支）。

会话 C 取证（点击侧边栏 Reboot 时盯串口）：
- a) 串口打印 `*** reset failed ***` → 软复位写被吞。候选修复：改走
  watchdog 过期复位（octwd，CONFIG_HW_WATCHDOG 在板上"仅在 watchdog_enable
  时运行"——先 `watchdog_enable` 再等超时）或经 CPLD 复位寄存器。
- b) 串口无任何输出、设备不复位 → 触发条件未满足。候选：设备侧 FIN 路径
  与 host 差异（重传/窗口）。修复 = 在 do_reset 前加 syslog 事件插桩定位。
- c) 串口卡死/设备失联 → `hw_watchdog_disable()`（octwd）阻塞。修复 =
  跳过 disable 或改异步。

取证结果回填本节后实施修复，进下一构建回归。

**✅ 取证结果（2026-12-02 用户回报）+ 修复已落地**：串口**无任何输出**、
设备不复位 → **b 支实锤**（触发条件未满足即静默取消；a/c 排除——若
do_reset 真被调用，u-boot 会打印 resetting...）。代码走查证实整条链
零 puts：do_reset 仅在"全部响应字节 ACK + tcp_core_close 入环成功"后
触发，浏览器离开/设备侧 FIN 环卡死则永远不触发。

修复（v6 构建）：
1. **强制兜底**：armed 后首个 service tick 锁定 5s 截止（
   PA220_WEB_REBOOT_FORCE_MS）；到期未排空 → 打印
   `[web] reboot forced after drain stall: inflight=%u win=%u state=%d`
   并强制 do_reset。浏览器契约不受影响（200 JSON 早已上线）。
2. **插桩**：armed 时 `[web] reboot armed...`；正常排空时
   `[web] response drained, resetting`。设备一次复现即可定位卡点。
3. host 单测 ub-13（UBOOT 65/0）：锁 5s 截止不误触发；超期强制触发并
   清状态。正常排空路径由 ub-12 原样覆盖。

**✅ 真根因定案（v6 设备实测 + 代码走查，2026-12-02）**：v6 的 armed
插桩在侧边栏点击后同样零输出 ⇒ 请求根本没以 POST 到达服务端。走查
reboot.html/main.js 实锤：ajax() 按 `options.data ? "POST" : "GET"` 选
方法，reboot 页没传 data ⇒ **一直发的是 GET /reboot** ⇒ POST-only 门
静默 405（仅 syslog，无串口）⇒ xhr.status≠200 ⇒ done 不触发 ⇒ 转圈
到永远。K7.5 以来"POST /reboot 无反应"是**页面层缺陷**，设备 TCP/
do_reset 路径从未被走到。v6 兜底强制复位仍然有效（若真有 POST 到达而
排空卡死）。v7 修复：main.js ajax 支持显式 `method`；reboot.html 传
`method:'POST'`；服务端对 /reboot 的非 POST 打一行串口
（`[web] /reboot rejected: method not POST`，兼容旧缓存页取证）。
fsdata 表 sha256=9cac5affa88b2c46…。

**后置待修 #3 页面层候选根因（v8 修复）**：走查 uboot.html 实锤——页面
要求输入确认令牌，但**从未显示令牌**（只显示 RAM CRC），APPLY-<ram_crc>
格式无任何交代 ⇒ 走查从未开始 ⇒ "页面升级无效"。v8：令牌显示在计划行 +
预填输入框（仍可改写验证）。页面 apply 主流程本身（fetch 显式 POST、
逐块 offset、重试 ≤3）走查无其它缺陷。页面升级实测在 v8 上进行：
串口应有 `[web] uboot plan armed total=… confirm=…` →
逐块 `[web] uboot apply off=… chunk=…` → `[web] uboot window verified
crc=…`；成功后 `sf read 0x20010000 0x250000 <len>` + `crc32` 对整文件值
对账。

**v8 谱系**：ee68e779，主 annotation 0c84ad1f…/1,527,208B=**0x174DA8**
（可烧）；product 209eb549…/0x174148 不可烧。

**会话 C 首轮 eMMC/页面升级实测（v8，2026-12-02）**：两处 armed 行均出现
（mmc lba=3968 sectors=94520 APPLY-5b58e78e ✓；uboot total=1527208
APPLY-6a1c8dd7 ✓）⇒ 上传/武装链路设备实证正常。但零 apply 行；
`mmc read 0x20000000 3968 0x17138` + `crc32` = 2b323bc8 ≠ 5b58e78e 且
`bootoctelf` 报 No elf image ⇒ **两条走查都未启动**（无 POST 到达写入器；
part2 区域内容未变=出厂内容）。判读要点：apply 走查需要**web 服务保持
运行 + 停留在已武装的页面上点"开始写入"**——控制台命令（mmc read 等）
必须等走查完成并 verified 后才做（foreground 服务占用控制台，停止服务
即断开页面轮询）。v9 加固：firmware.html 面板补齐令牌显示+预填
（uboot.html v8 同款）；两 apply builder 入口加 recv 行（门检查之前打印
confirm/offset）+ /uboot/plan /mmc/plan /mmc/apply 405 行——下一轮
"点击后串口是否有 recv 行"即决胜判据：有 recv+failed=请求到达被拒；
完全无声=走查根本没开始。

**v9 谱系**：782b1205，主 annotation fc25f5fe…/1,527,720B=**0x174FA8**
（可烧）；product f919ab2c…/0x174328 不可烧。

**✅ 后置待修 #3 第二候选实锤（v9 设备实测 2026-12-02）**：用户控制台
实录——GET /mmc/plan 与 /uboot/plan 轮询全部 `ERR_CONNECTION_TIMED_OUT`
（SYN 无应答），而上传本身成功 ⇒ **大上传 + /result 后 TCP 监听槽卡死在
非 LISTEN 状态且无恢复路径**（回 LISTEN 仅靠 TIME_WAIT retire；静默对端
把整个 web 服务拖死，面板自然永不出现）。v10 修复 = **listener guard**：
跟踪前进量（响应字节/体字节被接受、TCP 状态迁移），非 LISTEN 且 4s 零
前进 → `pa220_web_reset_listener()` 恢复监听（串口留痕
`[web] listener guard: no progress 4000ms state=… -- recovering`）；
armed reboot 遇静默对端 → guard 直接强制复位（不吞复位）。单测 ub-13/14
锁定（UBOOT 69/0）。

**v10 谱系**：eaa2aca3，主 annotation a05b1c49…/1,528,040B=**0x1750E8**
（可烧）；product fd4d549b…/0x174488 不可烧。

**会话 C 第二轮（v10 设备实测）**：guard 按设计触发
（`state=3 closing=0 ready=0`）但**静默恢复**——浏览器继续复用半开套接字：
upload 报 status 0/ERR_CONNECTION_RESET、uboot.html 轮询超时。v11 修复三件：
① tcp core 新增 `tcp_core_send_rst()`——guard 恢复前发 RST|ACK，浏览器
立即废弃旧套接字（串口留痕 `listener guard: RST sent after <ms> idle`）；
② 门限分级：空闲 keep-alive（ESTABLISHED 且无请求在途/无收尾）30s 才收，
在途卡死维持 4s；③ main.js /upload 网络死亡（status 0）干净重试一次
（2s 后新套接字）。单测 ub-15 锁定（UBOOT 72/0 + sanitized 全绿）。

**v11 谱系**：0f46b8fa，主 annotation 94e0ec12…/1,528,648B=**0x175348**
（可烧）；product 72980f82…/0x1746C8 不可烧。

## 2b. 参考源地图（uBootKit 来源澄清 + 修正，2026-12-02 用户指正）

**uBootKit 真源 = chenxin527/uboot-qsdk12.5-build**（IPQ 平台 u-boot-2016
树；此前误追 IronDemiGod/sdzbzyh 的 pa220-openwrt = PA-220 kernel/SDK 仓库，
与 uBootKit 无关）。其文档（README.md / doc/RELEASE.md）引用的外部仓库：

| 仓库 | 角色 | 对 PA-220 线的相关性 |
|---|---|---|
| chenxin527/uboot-qsdk12.5-build | uBootKit 本体（u-boot-2016/net/httpd.c+tcp.c+failsafe/fsdata） | **web 层权威参考**（见下） |
| chenxin527/uBootEnter | 启动中断工具 | 已集成（P9-1 CONFIG_PA220_UBOOTENTER、ubootenter hook patch） |
| chenxin527/meta-tools | nor-partition.xml 高通分区参考 | /sysinfo OEM SPI 分区表出处 |
| 1980490718/u-boot-2016 | flash 驱动参考 commits（W25Q512NW/F50D4G41XB/GD5F4GQ4R） | SPI 驱动备查 |
| N-wrt/asuswrt-ipq6018 | ASUSWRT tar 固件格式参考 | 固件格式兼容备查 |
| Yuzhii0718/bl-mt798x-dhcpd | DHCP 过滤（上级路由干扰）参考 | DHCP 语义备查 |
| pmyy-wt/jdc_re-cs-03 | 京东云固件兼容注记 | 不相关（IPQ） |

**web 层对照结论（实锤）**：
1. uBootKit 服务端 = MediaTek 2022 httpd（`tcp_listen` + 每连接回调），
   TCP 层 = **链表多连接栈**（`LIST_HEAD(conn_head)`，每连接独立
   TIME_WAIT/指数退避重传）——我们的 tcp_core 是单槽模型，这正是
   "上传后监听槽卡死→全服务失联"的架构根源。
2. **原版 reboot_handler 不做方法门禁**（GET/POST 都接受：200
   text/plain "rebooting" + connection_close=1；HTTP_CB_CLOSED 回调里
   `tcp_close_all_conn()` + `do_reset`）。原版 reboot.html 的 GET 行为
   在原版服务端上工作正常；我们在 K7.5 自加了 POST-only 门 → 与忠实
   移植的页面错配 = K7.5 "POST /reboot 无反应" 页面层根因。教训：
   **移植页面必须对照原版服务端 handler 语义**，不能只移植页面。
3. 原版重启模型 = 框架驱动的每连接生命周期回调（NEW/RESPONDING/
   CLOSED），复位发生在连接 CLOSED 回调——无排空死锁类问题。
4. 既有 v7 修复（页面显式 POST + 设备实证通过）保持不变；单槽架构的
   架构级修复（SYN 接管或多连接化）为后续工程项。

**谱系规则修正（本轮发现）**：主 annotation（较大者）= **PRODUCT 构建
（autoboot 窗口）= 可烧**；第二个 annotation（较小者）= RAM-test（无
窗口，不可烧）。v5-v11 设备实测烧的全部是主 annotation=product，逐一
吻合（此前手册中"product 不可烧"的标注反了，特此更正）。

**✅ v23：no-store 响应头（v22 HAR 0 apply 的页面侧定性 = 陈旧缓存页）**：
1. **v22 HAR 仍是 0 条 apply、轮询健康**——v22 页面 armed 即自动开写，
   这与 HAR 互斥 ⇒ **浏览器执行的是旧版缓存页**。服务器从未发任何
   缓存控制头（Chrome 启发式缓存同会话旧 firmware.html/main.js）——
   历代点击测试可能一直跑在旧页面代码上。
2. **v23 修复**：http_handler_build_header_ex 全响应注入
   `Cache-Control: no-store`；HTTP_HANDLER_HEADER_CAPACITY 192→256
   （backup 长 disposition + 新头溢出 192 导致 400，BACKUP 套件抓出
   并回归 40/0）；foreground 期望头同步（FOREGROUND 165/0）。全套件
   绿 + 双 sanitized 绿。
3. **兼容层现状澄清**：服务器逐响应 Connection: close（第 719 行硬编
   码）——浏览器每请求一连接，slot 在 LISTEN/ESTABLISHED/TIME_WAIT
   间循环；v21 接管不变式在该循环下自洽（v22/v23 串口的 state 8 接管
   即 close 循环的 TIME_WAIT 段）。页面加载期 pending 洪流 = 突发并行
   资产请求排队（资产流式期间 req=1），不阻塞点击路径。
4. **用户操作要求**：烧 v23 后**一次硬刷新（Ctrl+F5）或重开浏览器**
   ——此后任何版本页面必然最新。

5. **发布**：CI 47060800731 GREEN，publish 79465bdc；v23 BIN
   sha16=dd751f96dc1818f8 / 0x177188 / 1,536,392 B / crc32 **1aa28aa2**
   （现行 latest，比 v22 +64 B = 新头注入）。

**✅ v22：uBootKit 一键语义（用户指令"参考 ubootkit 设计逻辑"落地，
三份 HAR 0 条 apply 的结构性终结）**：
1. **用户定性正确**：三版 HAR（91/112/94 条）一致显示 armed plan 轮询
   健康而 0 条 apply——多段式（上传→继续→等面板→再点开始写入）偏离
   uBootKit 的一键设计本身就是缺陷源。页面按钮即 K4 合同的
   continueBtn("更新") + updateRebootBtn("更新并重启")。
2. **页面 v22**：armed 即**自动开写**（pollPlan 检测到 confirm →
   showPanel + applyChunks()，无第二次点击、无 token 重输）；面板退化为
   纯进度显示（表单行隐藏）。用户操作 = 上传 → 点【更新】或
   【更新并重启】→ 进度条 → 完成，与 uBootKit 完全一致。
3. **服务端 v22**：/result 解析 auto_reboot → pa220_web_apply_reboot
   置位；**mmc verified 即刻置 reboot_pending** → 既有 K7.5 close 路径
   在响应排空后 do_reset（串口行 `auto_reboot: reset follows…`）。
   【更新并重启】从此全自动。新上传照旧作废 flag。EMMC 套件新增场景：
   auto_reboot=true → 单块 apply → done → do_reset_stub_count 恰 +1
   （52/0）。
4. v21 的 TCP 旗标生命周期修复保留（TIME_WAIT 136/0 端到端回归）——
   一键流让 apply 在 /result 后 1 秒内自动开始，轮询连接的交换间隙
   接管路径成为主通道。

**✅ v21：旗标生命周期收口（v20 HAR+串口实锤：0 条 apply + state 3
pending 洪流 = "交换间隙"条件被陈旧旗标永久封死）**：
1. **v20 HAR（112 条）判读**：仍是 **0 条 POST /mmc/apply**；上传/
   result/轮询全部健康。串口：接管只发生在 state 7/8（FIN/TIME_WAIT，
   即浏览器主动丢弃连接后），state 3（ESTABLISHED）期间外来 SYN 全部
   pending——**三个响应期旗标从不复位**导致"间隙"永不可达：
   request_started（commit 后仍 1）、response_ready（写完后仍 1 →
   busy 永真）、upload_active=2（捕获后滞留）。
2. **v21 生命周期修复**：①8 个响应提交点统一 `request_started=0`、
   `upload_active=0`；②service_tx 在响应**写完**（header+body 全部
   进入核心环，backup 分块重填期除外）即 `response_ready=0`——FIN
   路径不受影响（等待 ACK 的 close 逻辑原样保留，backup 流式修复了
   误提前 FIN 的回归，BACKUP 40/0 实证）；③新增
   `tcp_core_rx_pending()`（tcp.h/tcp.c）：同一以太批次中请求字节已
   缓冲未读时禁止接管（防半请求被杀）。
3. **结果**：轮询连接在两次轮询之间即满足 served=1/req=0/ready=0/
   rxpend=0 → 点击的新连接**立即接管**（RST 轮询连接，轮询下一秒
   自愈），不再等浏览器丢弃。pending 日志升级为全状态
   （served/req/ready/rxpend），下份串口可完全归因。
4. 测试：TIME_WAIT 136/0（新增端到端回归：真实交换+ACK 排空后外来
   SYN 立即接管）、全套件绿（FOREGROUND 165/0、BACKUP 40/0、
   UBOOT 74/0、EMMC 50/0、UPLOAD 45/0、FSDATA 68/0、WEBENV 58/0）+
   双 sanitized 绿。

**✅ v20：HAR+串口双证据闭环（页面静默 return + 空壳僵尸/终端态两个
不变式漏洞）**：
1. **用户提交 HAR（192.168.1.1.har，91 条目）判读**：90s 窗口内
   POST /upload 200（48MB, 36s）、POST /result 200（armed, part3/
   8004032/APPLY-5b58e78e）、/mmc/plan 轮询健康（48ms）——**整段没有
   POST /mmc/apply** = 点击时浏览器从未发请求 = 页面 click 处理的
   `if (busy || !armed) return;` **完全静默**。上传→点【继续】之间
   ~55s plan 处于解除武装态（设计如此：新上传作废旧计划），旧面板
   仍可见（残留 token）→ 点击落入静默 return。HAR 还实锤轮询在上传
   期间的 SYN 重退排队（时长 31s→1s 递减序列）。
2. **页面 v20（固件页）**：① armed 轮询**总是**覆写 confirm 输入为
   当前 token（残留 token 引发的 mismatch 静默类被消灭）；② plan
   解除武装**总是**隐藏面板+清空 gate；③ click 的 busy/!armed 两条
   静默 return 全部改为面板状态行显式提示（新 i18n 键
   uboot.apply.busy / uboot.apply.not_armed，zh+en）——**点击不可能
   再无任何反馈**。
3. **服务器 v20（不变式补完，串口 pending 洪流实锤）**：
   a) **空壳 ESTABLISHED 僵尸**（握手完成 0 字节、conn_served=0、
      无请求、slot 静默 ≥2s）→ 接管——不可能相位锁：轮询流量一旦
      完成即置 conn_served（走另一分支），真僵尸无流量故年龄必增长；
   b) **终端态无视 closing 旗标**：LAST_ACK 等终端态 + response_
      closing=1 时 v19 误 RST（日志 `state 8 flags 0x02 -- RST` 多条）
      ——终端态接管只需 upload_active!=2（上传必为 ESTABLISHED）；
   c) 杂段 RST / 忙等待 / 握手保护不变。
4. 测试：TIME_WAIT 129/0（空壳僵尸 2.1s 接管、LAST_ACK+closing 接
   管）、全套件绿 + 双 sanitized 绿。fsdata sha 5268e45d…。

**✅ v19：状态不变式收口（放弃一切时间门）+ 取证规程交付（用户批评落地）**：
1. **方法论修正（用户明确批评"原地踏步/无用功"）**：v15→v18 用时间门
   近似 uBootKit"总是接受新连接"语义是错误路线：v16 抢占握手（风暴）、
   v17 3s 门被 1Hz 轮询永久 fresh 锁死、v18 600ms 门被 Chrome 1s SYN
   重传**相位锁定**（同一端口重试永远落在门内=设备日志 50+ 同端口对）。
   **时间不是正确的变量，状态才是。**
2. **v19 不变式**：跨端口 SYN 恰在"无活连接可被抢占"时接管——
   a) 槽处于终端态（FIN_WAIT_1/2、CLOSE_WAIT、CLOSING、LAST_ACK、
      TIME_WAIT）→ 立即接管；
   b) 槽 ESTABLISHED 且 **conn_served**（本连接已完成 ≥1 次完整响应，
      8 处响应提交点统一置位）且无进行中请求 → 请求间隙 → 立即接管
      （被抢占的轮询下一 tick 自愈）；
   c) 握手中/从未服务过/请求中 → **静默等待**（不 RST——RST 就是 v16
      风暴；浏览器 TCP 层重传，槽一空闲即被服务）；
   d) 忙（上传/响应发送中）→ 静默等待；杂段（非 SYN 外来数据）→ RST
      （不变，v15 黑洞防线）。
   时间门 PA220_WEB_IDLE_ADOPT_MS 删除。v16 风暴结构性不可能（不再
   抢占握手），v17/v18 相位锁结构性不可能（无时间窗）。
3. **取证规程（交付用户，其正当要求）**：v19 上页面前：F12→Network→
   清空→点开始写入→读 `apply` 行状态（(a) 连接错误=浏览器放弃；
   (b) 有响应=看 JSON/状态码）+ 串口行配对。判读表见回复。
4. 测试：TIME_WAIT 123/0（fresh 静默等待/请求中保护/间隙立即接管+
   served 清零/终端态立即接管/握手中静默）、WEBENV 58/0、双 sanitized。

**✅ v18：轮询活锁修复（600ms 门 + 终端态立即接管）+ part3 LBA 算术修正
（v17 设备日志双实锤）**：
1. **v17 活锁**：面板 1Hz 轮询使服务槽**永远 fresh**（年龄恒 <3000ms）；
   点击"开始写入"时浏览器必须为并发 POST 开**新连接**（轮询占用池内
   连接）→ 该 SYN 永远被 `stray SYN -- RST (slot fresh)`（日志 50+ 条）
   → POST 永远进不来 = "写入无预期反馈"。
2. **v18 = PA220_WEB_IDLE_ADOPT_MS 600**：仍长于页面加载突发间隔
   (~100ms)（无 v16 风暴回归），又落在轮询 ~900ms 间隙内（点击第一次
   重试即入）；**终端态槽（CLOSE_WAIT/CLOSING/LAST_ACK 半关闭僵尸）
   立即接管**，不受年龄门限制（无可被抢占的活连接）。SYN_RECEIVED/
   忙槽保护不变。TIME_WAIT 119/0（新增终端态立即接管用例）。
3. **part3 LBA 修正（我的算术错误，设备日志 `lba=8004032` 实锤）**：
   4,098,064,384B ÷ 512 = **8004032 = 0x7A21C0**（2026-12-04 更正：此处原写 0x7A2420，那是 8004640，十六进制算错，偏入 part3 608 扇区；用户设备上的 bootcmd 用的是正确的 0x7A21c0）（此前误算 8007968=
   0x7A3120，多 3936 扇区 ~1.97MB）。设备 MBR 与面板 plan（读 MBR）
   一直正确（`lba=8004032`）；测试夹具原值 8004032 本就对，被我"改错"
   现已恢复。**此前 CLI 写入 0x7A3120 偏入 part3 内部 ~1.97MB**（crc
   写读自洽但不在分区起点，属良性废数据）。正确命令 =
   `mmc write 0x20000000 0x7A21C0 0x17138` / 读回同址。bootcmd 模板：
   `mmc read 0x21000000 0x7A21C0 0x17138 && bootoctlinux 0x21000000
   numcores=4 endbootargs mem=0`。
4. **自动启动（用户问题）**：bootcmd 在 web allowlist（env 页可改），
   console 亦可直接：`setenv bootcmd 'mmc read 0x21000000 0x7A21C0
   0x17138 && bootoctlinux 0x21000000 numcores=4 endbootargs mem=0'` +
   `setenv bootdelay 2` + `saveenv` + reset。bootdelay=5 现值可缩短。

**✅ v17：年龄门接管（v16 设备日志实锤：投机并行连接互踩风暴）**：
1. **v16 设备日志判读**：`supersedes slot (port X state 2)` 的 state 2 =
   **SYN_RECEIVED**——Chrome 开页时**投机并行开 2-6 条连接**，v16 的"新
   SYN 见面即接管"把毫秒龄的握手/请求也掐死 → 每条连接被下一条顶掉、
   请求全部 RST → Chrome 无限重开新端口（日志 50+ 端口风暴）→ 什么都不
   收敛。
2. **v17 = PA220_WEB_IDLE_ADOPT_MS 3000 年龄门**：跨端口 SYN 仅当
   `!busy && now-progress_ms >= 3000`（真僵尸：浏览器丢弃的 keep-alive
   必然陈旧数秒）才接管；否则 **RST 新端口**（浏览器回退池内健康连接，
   槽连接的请求永远被服务）。面板 1Hz 轮询使活槽常新；TX/RX/状态迁移
   刷新语义（v12）不变；杂段/握手期外部 SYN → RST；TIME_WAIT 四元组
   路径优先级不变（5555 用例回归原断言）。
3. 测试：TIME_WAIT 117/0（新增 fresh 槽 RST 保护 + 3100ms 后接管 + 忙
   RST + 杂段 RST）、WEBENV 58/0、双 sanitized 绿。

**✅ v16：v15 回归修复（RST 策略）+ 侧边栏 env 入口（设备日志实锤）**：
1. **v15 设备实测回归**：Chrome 对同 host 保持**多条并行 keep-alive**；
   连接 4813 的 SYN 被 v15 接管后，仍在浏览器池中的 4812 上的后续请求
   （style.css/main.js len 314/331/469、上传 POST）被 `stray segment …
   -- dropped` 永久吃掉 → 页面丢样式丢脚本 = "单纯文字"、上传失败。
   静默丢弃 = 单槽架构的致命策略。
2. **v16 = RST 策略**：跨端口段一律回 **RST|ACK**（`tcp_core_send_rst`
   + scratch 连接副本：snd_nxt=段 ack、rcv_nxt=seq+len(+SYN/FIN)）——
   浏览器收到 RST 立即作废该池连接并重开新连接 → 被采纳的槽服务之。
   接管路径同时 RST 被取代的旧连接（活 peer 立即重发）。上传中
   （upload_active==2/response_ready/closing）跨端口 SYN → RST 新端口
   （保护上传，浏览器 catch 重试）。串口文案更新
   （supersedes slot … with RST / stray segment … -- RST）。
3. **侧边栏**：system 段新增 env.html（nav.env 键 v9 已有）；fsdata 重生
   （sha c6316b69…）。测试：TIME_WAIT 套件 +7 条 RST 断言（113/0）、
   全套件绿 + 双 sanitized 绿。

**✅ v15：点击无反应根因修复 + env 页面上线（K8.5）**：
1. **v14 点击无反应根因（代码级实锤）**：浏览器轮询用连接 A；上传结束后
   浏览器侧关闭 A，服务器槽仍持 ESTABLISHED 僵尸；点击时浏览器开**新连接
   B**（不同源端口），rx else 分支只校验**源 IP**（不查端口）→ B 的 SYN 落进
   4 元组不匹配的核心被静默吞掉 → 串口零输出、fetch 干等超时。v13 的终端态
   接管不覆盖 ESTABLISHED，且其同端口路径在 reset_listener 清 peer 后未重新
   learn（SYN-ACK 发不出，一并修复）。
2. **v15 rx 策略**：源端口 = 连接身份。非 LISTEN 态收到**其他端口的裸 SYN**：
   槽空闲（非 upload_active==2/response_ready/response_closing）→ 接管
   （re-listen + 重学 L2 peer + 放行 SYN，日志 `new SYN port %u supersedes
   idle slot`）；槽忙 → 忽略+日志。其他端口的非 SYN 段 → 丢弃+日志。
   同端口终端态 SYN 接管保留（v13 语义 + peer 重学修复）。
3. **env API（uBootKit text/plain 契约，冻结 main.js 即客户端）**：
   GET /env/list = printenv 行格式（可编辑集）；POST /env/set|unset|
   reset/single|reset/all|restore = 成功 200 "ok"，失败 400 text。
   **allowlist 13 键默认拒绝**：bootcmd bootdelay bootpart loadaddr
   ramimage ipaddr serverip netmask gatewayip dnsip autoload ethact
   ethprime；restore 按 allowlist 过滤整份 printenv dump（契约键永不动）。
   saveenv() 在应答前落盘。表单捕获复用 result_capture 管线（envfile
   字段上限 2048）。
4. **页面**：env.html = uBootKit 原版字节级拷贝（4064B）；firmware.html 新增
   installTarget 分区选择器（/api/storage 填充，空=服务器缺省 part3）；
   main.js continue() 追加 target 字段。fsdata 重生成（12 资产，sha
   108d3635…）。boot 分区引导 = env 页改 bootcmd（模板：
   `mmc read 0x21000000 0x<lba_hex> 0x18000 && bootoctlinux 0x21000000
   numcores=4 endbootargs mem=0`，part3=0x7A3120）。
5. **测试**：新增 test_webenv.c（9 场景 58 检查：list/set/default-deny/
   unset/reset-single/no-default/405/restore 过滤/reset-all，全走真实
   dispatcher）；timewait 套件 +30 检查（空闲僵尸接管/忙保护/杂段丢弃）；
   全套件绿（WEBENV 58/0、UBOOT 74/0、EMMC 50/0、UPLOAD 45/0、BACKUP 40/0、
   FSDATA 68/0、FOREGROUND 165/0、TIME_WAIT 106/0）+ 双 sanitized 绿。
   harness：environment.h 增加 saveenv/getenv_default shim；foreground
   存根升级为表存储。

**✅ RAM 引导打通 + mmc 十六进制陷阱 + 装机选项/env 页面立项（2026-12-02 设备实录）**：
1. **RAM 引导成功（里程碑）**：`bootoctlinux 0x20000000 numcores=4
   endbootargs mem=0` → Linux 6.12.112（OpenWrt GCC 14.3 r33311）起核成功
   ——上传→RAM 校验→内核引导全链路实证。bootoctelf 的 32 位限制确认
   绕开。
2. **loadaddr 澄清**：本仓库上传缓冲 = `$loadaddr` env（缺省
   **0x20000000**，PA220_WEB_FALLBACK_LOAD_ADDR）；上游板级 env 缺省
   0x21000000——两者都是合法可引导地址，本次 0x20000000 引导成功即为
   佐证。无冲突；后续 armed 行将附上传基址。
3. **mmc 命令十六进制陷阱（实锤 @ cmd_mmc.c:352）**：
   `blk/cnt = simple_strtoul(argv, NULL, 16)` ——**块号/长度按十六进制
   解析**。十进制 `8007968` 被读作 0x8007968=134,248,808 → 越界
   （max 0x3720000=57,802,752 扇区与 /sysinfo capacity 一致）。**正确命令
   = `mmc write 0x20000000 0x7A3120 0x17138`**（0x7A3120=8007968=part3
   起始）。此前给的十进制 LBA 命令作废。web 写入路径不受影响（LBA 来自
   plan 的 u64，不经 CLI 解析）。
4. **网页写入"终端无反应"**：报告出自上一构建（v12）；v13+ 的
   recv/rejected/SYN 接管插桩未上设备——重烧 v14 后点击即有判据。
5. **新功能立项（用户指令，K8.5 范围）**：
   - **env 编辑页面**（参考 uBootKit failsafe/modules/env.c + env.html）：
     GET /env/list、POST /env/set、POST /env/del、POST /env/reset，
     set/del 后 saveenv；**严格 allowlist**（bootcmd/bootdelay/bootpart/
     ipaddr/serverip/loadaddr 等用户键；web 恢复契约键与网络运行时键
     禁改）。
   - **装机选项**：repartition 与否；不重分区时用户选目标分区（part1-8）
     与引导分区。引导分区选择落地 = 通过 env API 改 bootcmd/bootpart
     模板（与 env 页面同一授权面）。

**✅ 目标分区改为 part3 + 内存引导权威方法（用户指令 + IronDemiGod 文档，v14）**：
1. **默认写入分区 part3**（工厂 sysroot 槽 2）：缺省 target 2→3（服务器
   单点改动；页面 continue 本就不发 target）。真机 /sysinfo：part3 起始
   4,098,064,384B = **LBA 8007968**，容量 8000064 扇区（≥ 94520 ✓）。
   part2 保持出厂内容（回滚友好）。测试夹具对齐 8007968 + fk 按窗口平移
   映射 + 表单省略 target 锁定新缺省（EMMC 50/0、UPLOAD 45/0）。
2. **内存引导权威方法（IronDemiGod/pa220-openwrt 文档+源码）**：
   `bootoctelf` 只装 32 位 ELF（OpenWrt octeon 内核是 ELF64 → 必败）；
   **`bootoctlinux` 才是 Linux 加载器**（64 位 ELF 支持）。权威用法 =
   板级 `linux_ram` 环境脚本：`bootoctlinux ${loadaddr} numcores=4
   endbootargs mem=0`，loadaddr 默认 **0x21000000**（CONFIG_EXTRA_ENV）。
   上游 bootcmd = `ext2load mmc 0:1 0x21000000 /vmlinux.oct3-mp ||
   …bak; bootoctlinux 0x21000000 numcores=4 endbootargs`（p1 ext3 内核 +
   p2 root 的 pa220-install 后布局；本 K8 part3 实验在其之前的工厂表上
   进行，持久化引导需手动 mmc read + bootoctlinux 或后续授权改 bootcmd）。
   上游完整流程（INSTALLATION.md）：自研 u-boot `run linux_ram` →
   OpenWrt 内 `pa220-install <tftp>` 整盘重分区（p1=256MiB ext3 内核、
   p2=ext4 root）→ 28s 启动。

**✅ 后置待修 #3 第三候选实锤 + 误判更正（v11 设备实测 2026-12-02）**：
上传 initramfs 在 **11%** 被杀（~5.3MB ≈ 4s @ 实测 1.3MB/s）——数字自证：
**guard 的 4s in-flight 门槛一直在杀上传**。进度追踪器只刷新于 TX 字节
被接受与 TCP 状态迁移，而上传 = 纯 RX（无迁移、无响应）→ 进度计停在
连接建立时刻 → 4s 到 → 杀。v10 轮的 `state=3 closing=0 ready=0` 实为
被杀的上传连接（当时误读为空闲 keep-alive，特此更正）。v12 修复：
① RX 侧刷新——任何 peer 流量都证明槽活着（tcp_core_input 后无条件刷新
progress_ms）；② 4s 门槛只用于**排空停摆**（server 欠字节：
response_ready||response_closing），其余（空闲 + 长上传）一律 30s 窗口；
③ ub-16 锁定上传场景（10s 存活、真停摆 35s 收回）；ub-14/15 显式化
标志隔离（UBOOT 74/0）。

**Q1 修正（artifact egress）已验证生效**：CI 工作流新增"Publish
flashable BIN"步骤（commit 回推分支 artifacts/pa220/builds/latest/）；
首版误发 RAM-test BIN（0x1746C8），已改发 pa220-output-product（product
构建）。自此可烧 BIN 从 git 直接拉取（github.com 在沙箱白名单内），
无需人工上传。**首条发布已验证**：CI 46842108300 GREEN，发布 commit
55a95c2f，BIN=f4c8e52b…/1,528,648B=**0x175348**（bb673cec 源 = v11 谱系
+ workflow 变更，sha256 见 .sha256 sidecar）。首版曾误发 RAM-test BIN 与
一次瞬时 push 失败（已加 stderr annotation 自诊断，复跑即过）。

**v7 设备验收脚本**：点侧边栏 Reboot → 串口应依次出现
`[web] reboot armed; reset follows once the response drains` →
（正常）`[web] response drained, resetting` 或（5s 兜底）
`[web] reboot forced after drain stall: …` → 设备复位。
另：tftpboot 拒裸 BIN 为已知设计（PA220 tftp 校验 OCTEON 头），
页面上传 + RAM 写入即正确替代路径。

**✅ 设备验收通过（2026-12-02 用户串口实录）**：v7 点侧边栏 Reboot →
`[web] reboot armed; reset follows once the response drains` →
`[web] response drained, resetting` → 设备复位。走的是**正常排空路径**
（5s 兜底未启用）。后置待修 #2 **CLOSED**：根因=页面 GET/POST 选择缺陷
（v7 已修），设备 TCP/do_reset 链路本身健康。

## 2. eMMC 安装实测主流程（逐项授权）

材料：artifacts/pa220/os-images/
- `openwrt-octeon-generic-pan_pa-220-initramfs-kernel.bin` 48,394,104B
  sha256 a09054ed…（K6 同源镜像）
- `openwrt-octeon-generic-pan_pa-220-targz-sysupgrade.tar` 25,631,408B
  sha256 6cc61fa5…

流程（每一步开始前向用户公布对象/范围/备份/恢复并等确认）：

1. **initramfs 上传**（非破坏，RAM-only）：/firmware.html 上传 48MB ELF →
   成功 JSON（size/type=elf）。上传走 RAM 暂存（loadaddr 0x20000000 +
   TOP_MARGIN，1GiB DRAM 内校验已过）。
2. **POST /result 计划**（非破坏）：eMMC 安装计划（existing 模式，默认
   target 分区 2 = start_lba 3968）。核对 JSON 的 target_start_lba /
   required_sectors 与 fab 布局一致后才进入写入授权。
3. **实际写入 eMMC**【破坏，逐项授权】：`/result` 仍只出冻结计划不写盘
   （K5 契约不变），写入走 K8 新增执行器：

   ### 2a. eMMC 写入执行器契约（已实现 + host 走查 EMMC 50/0 PASS）

   - **静默武装**：POST /result（eMMC 计划 OK）后服务端记住
     start_lba/payload_offset/payload_size/ram_crc/token，不改变 /result
     响应。任何新上传解除武装。
   - **GET /mmc/plan**（只读）→ `{status:success, info:{...计划字段...
       mode:"mmc", target_flash:"mmc", target_partition, start_lba,
       payload_offset, payload_size, chunk_bytes:131072, ram_crc,
       applied, confirm:"APPLY-%08x"}}`。confirm 由 ram_crc 派生，
       firmware.html 页面预填。
   - **POST /mmc/apply**（multipart：`confirm` 必须字面等于 confirm，
     `offset` 十六进制 `0x...` 逐块游标）→ 每调用写一个 128KiB 块：
     RAM 重解析拒 OCTEON 头 → RAM CRC 重核 → 512B 对齐检查 →
     整扇区直写 + 尾扇区零填充弹垫写 → 4KiB 分段回读逐字节比对 →
     `{status:success, info:{mode:"mmc_apply", written, next_offset,
       done, chunk_crc, verified}}`。末块自动全区域 CRC 终验并解除武装。
   - **错误码**：not_armed / confirm_mismatch / bad_offset /
     write_failed / verify_failed / flash_unavailable。
   - **无擦除**：eMMC 覆写语义（与 SPI sf erase+write 不同）；405 表
     `/mmc/apply`=POST、`/mmc/plan`=GET。
   - **host 走查**：tests/host/http_lifecycle/test_emmc.c（伪 32MiB
     eMMC ramdisk + block_write/read shim）场景 mc-1..8：405 门 /
     not_armed / 320KiB 上传 /result 冻结契约+静默武装 / plan 字段 /
     错 token 不写盘 / 坏 offset / 三块游标 walk（131072+131072+65536，
     done:1 verified:1 + ramdisk 逐字节 memcmp）/ 完成即 disarm /
     新上传重武装单块完成。修掉一处 LBA 双重偏移（读回把 chunk 内
     偏移又加了一遍，chunk0 off=0 侥幸通过）——设备侧同代码不受影响。

   **前置硬门**：~~第 0 步比对必须全 SAME~~ ✅ 已按归档制达成（见 §0，
   V7 dump 归档 + 四区 SAME + custom=v7 实证）。分区表备份改用 **/sysinfo
   JSON 留档**（bulk p2 导出 = 4GB 级、 impractical；eMMC 写入为覆写语义，
   中途失败回滚 = 重跑写入；SPI 侧回滚资产 = V7 dump 已完备）。

   **插桩契约（v6）**：每步设备操作都会在串口留痕——armed 时
   `[web] mmc plan armed lba=… sectors=… confirm=…`；每个 apply 调用
   `[web] mmc apply off=… chunk=… lba=…[ final]`；任何失败
   `[web] mmc apply failed: <code> (<msg>)`；终验成功
   `[web] mmc region verified crc=…`。uBoot SPI 升级链（/uboot/apply）
   同款插桩（`uboot plan armed` / `uboot apply off=… chunk=…` /
   `uboot window verified`）——页面升级"串口无输出"的取证盲区就此消除。
4. **initramfs 引导验证**：写入后 bootm 引导 initramfs（内存 OS，不动
   flash），确认 OpenWRT 起网。
5. **sysupgrade**：initramfs 内通过 sysupgrade.tar 完成持久化安装
   （该步骤走 OpenWRT 自己的写路径，不在 U-Boot 侧授权范围）。
6. **回归验收**：断电重启 → U-Boot v3 → bootcmd 引导 eMMC 分区 2 的
   OpenWRT；/sysinfo 与升级/备份页面在 OpenWRT 接管后不再可达（正常）。

## 3. K8 关闭判据

- [ ] 第 0 步比对全 SAME（A 线终端验收 + 回滚基准归档 raw_spi 上传
      reports/pa220/K8/evidence/）
- [x] eMMC 写入执行器 host 走查（EMMC 50/0 PASS + 全回归绿 + sanitized）
- [ ] 重启问题根因定案（a/b/c 之一）并修复入构建
- [ ] initramfs 上传 + 计划核对（非破坏步骤）
- [ ] eMMC 写入执行器交付（逐块授权 + 回读校验）并通过 host 回归
- [ ] 设备 eMMC 安装实测成功、断电重启进 OpenWRT
- [ ] 回归矩阵全绿 + CI 绿
- 完成后进 K9（发布报告）。

## v24 —— 页面永不写入的真根因（两层缺陷 + 浏览器级复现与修复）

**定性修正**：用户声明历代测试均用无痕模式 ⇒ v23 的"缓存旧页面"理论**证伪**。
对 v23 HAR 重新取证（`192.168.1.1_v23.har`，91 条，POST /upload 200、
POST /result 200 由 main.js:2041 发出、plan 轮询 76×200+7×st=0）发现：

1. **缺陷 A（服务器，一字 bug）**：armed 后 `/mmc/plan` 响应 body 全部
   **不是合法 JSON**——根对象的第三个闭括号丢失（`"confirm":"…"}}` 应为
   `"}}}`）。body 368B 与 Content-Length 自洽，故传输层"正常"。
   v23 HAR 20/20 条损坏；v22 HAR 34/34 条同样损坏（v22 的"缓存"误判
   实为同一缺陷）。浏览器侧 `r.json()` 每次抛 SyntaxError，被
   pollPlan 的 `.catch(function(){})` **静默吞掉** ⇒ armed 分支永不执行
   ⇒ 0 条 POST /mmc/apply、无面板、无报错、轮询永续。not_armed 的
   84B fail JSON 括号平衡、完全合法 ⇒ "未武装"阶段一切正常。
   修复：`cmd_pa220_web.c` MMC plan 构造格式串 `}}` → `}}}`（对比
   /uboot/plan 构造本来就是三括号）。
2. **缺陷 B（页面，DOM 生命周期）**：main.js（冻结前端）
   `FileUploadComponent.initForPage()` 取 `container = document.body`
   并 `render()` → **`body.innerHTML` 整体重建**——静态 firmware.html
   里的 #mmcApply 面板、#mmcConfirm/#mmcApplyBtn 等节点连同按钮绑定
   在 `appInit('firmware')` 一刻**全部销毁**。旧 showPanel 首行
   `$("mmcApply")=null → if(!panel) return;` 静默返回（armed 不置位、
   token 不设置）；手动按钮 click 也因 load 时节点已死而从未绑定。
   jsdom 探针实证：页面加载后 `getElementById('mmcApply') === null`，
   而 `upload-container`（main.js 模板标记）存在。
   修复：firmware.html 新增 `ensureApplyPanel()`——showPanel 首行调用，
   面板缺失即在**重建后的活 DOM**（.main）中动态重建整棵面板子树并
   绑定按钮（`t("uboot.apply.start")` 文案、v20 无静默返回语义保留）。
3. **浏览器级复现/证明（tests/host/browser-sim/）**：jsdom+undici 真实
   fetch 跑设备原版 main.js+firmware.html，mock 按 HAR 契约回放：
   - 损坏 JSON（=设备现状）+ 打补丁页面 → **0 条 apply、轮询永续、无
     任何报错**（逐字节复现 v22/v23 设备行为）；
   - 合法 JSON + 打补丁页面 → armed 首轮询即 showPanel（面板
     display:block，"Plan armed — window [eMMC p3 lba 8004032]"）→
     **POST /mmc/apply 连发 233 条**，chunk 步进 next_offset 正常推进
     ⇒ 一键流完整成立。
4. **测试缺口修补**：`test_emmc.c` 新增 `mc_json_balanced()`（字符串
   感知的括号平衡校验）挂到全部三处 /mmc/plan 交换（not_armed、armed、
   mc-8 重武装）——EMMC 52→**55 检查**。旧断言只查子串，结构损坏不可见。
5. 回归：全套件绿（WEBENV 58/0、FOREGROUND 235/0、FSDATA 68/0、
   BACKUP 40/0、UBOOT 74/0、EMMC 55/0、UPLOAD 45/0、TIME_WAIT 136/0、
   双 sanitized 绿）。fsdata 重生成 sha256=974c2ba32c50bcb4…。
6. **v24 发布**：P5-2C OCTEON CI **47077269742 GREEN**（17m 慢 runner），
   publish **b974f290**；BIN sha16=**e62fd5467beaf4ae** / **0x177348** /
   1,536,840 B / crc32 **aef7bb9d**（比 v23 +448 B = plan JSON 闭括号 +
   ensureApplyPanel 页面代码）。另注：同日误派上游通用"构建并发布"
   （build-and-release.yml，Release 26.12.03-17.16.27-d8d8e52，ipq 系列，
   与 PA-220 无关）——PA-220 产物通道**只有** P5-2C OCTEON 工作流。
7. **v24 预期设备行为**（首次可验证的一键流）：点【更新】→
   `[web] mmc apply: recv confirm=APPLY-5b58e78e offset=0x0` → 370 块
   （369×128KiB+尾块 28,536B）→ `[web] mmc region verified crc=5b58e78e`
   → v22 起验证后自动重启。若仍失败，取证顺序：串口 apply recv 行 ⇒
   HAR 中 POST /mmc/apply 的请求体 confirm 值。

## v25 —— v24 设备复测四缺陷（假完成 / 写慢 / 尾块丢失 / network 404）

### 输入：v24 设备复测（阶段性通过）+ 475 条 HAR 取证

用户烧 v24（e62fd546）实测：一键流**首次走通**——串口
`mmc plan armed … APPLY-5b58e78e` → 370 块 → `mmc region verified crc=5b58e78e`，
但**未重启**，页面随后还撞了一次 `not_armed`；且页面在写入期间就宣告"更新成功"。
用户裁定：走通≠交付，四缺陷必须修完并更新交接文档。

### 取证要点（HAR 192.168.1.1_v24.har，475 条）

- plan 94×200 + 8×status0；apply 371（370×200 + 1×status0）；首 apply t=54.05s、
  末 t=1063.90s；gap 中位 2.664s（wait≈2657ms/块）；首块 14.66s。
- **速度**：读调用（8 扇区/次）≈0.55ms ≈9MB/s vs 写调用（128KiB/次）≈2.6s
  ≈48KB/s → 对未擦除 NAND 区覆写（卡内读-擦-编）。
- **尾块**：status0（blocked=8201ms 未发出）→ 62ms 后重试 not_armed；
  0x2e00000 响应 next_offset=48,365,568 正确推进；配对严格 +1，唯一丢失 done=1。
- 排除：request timeout=10s（有 `!response_ready` 保护）、tcp core
  RETRANSMIT=1000/IDLE=30000/TIME_WAIT=60000ms——均非元凶；
  坐实 **listener guard 4s 窗口**在 >4s final 处理器（12,288×4KiB 回读）
  期间耗尽，完成后首 tick RST 掉 ready=1 连接。
- Octeon MMC 驱动源码不在本 checkout（仅 CI 树）——定性由 HAR 数据完成。

### 修复（commit 69f2d1d5，全套件绿）

1. **速度（cmd_pa220_web.c）**：armed 后首 chunk 前对计划区一次
   `d->block_erase(start, cnt)`（part.h:38 → mmc.c:1638 mmc_berase），
   串口 `mmc region erase …` / `mmc region erased`；驱动无 erase op 自动退回
   旧行为。host shim include/mmc.h 加成员 + 假设备 memset 0xFF；
   EMMC 套件新断言：同计划恰擦一次（fk_erase_calls==1 贯穿 chunk0/1/重复/2）。
2. **guard（cmd_pa220_web.c pa220_web_service）**：response_ready 0→1 转换时
   刷新 progress 窗口——长处理器（final 校验）构建出的响应不再被第一个 tick
   RST；真正卡死的 drain 仍 4s 触发。
3. **幂等 replay（cmd_pa220_web.c）**：已 done 的 mmc/uboot 计划对携带其自身
   confirm 的 apply 回放存储的 done=1/verified=1 载荷（written:0）；
   错误 token 仍诚实 not_armed。UBOOT/EMMC 套件各加 replay 断言。
4. **network 端点（cmd_pa220_web.c）**：GET /network/info（缺省回退出厂默认）、
   POST /network/set（校验 ipaddr/netmask/serverip；netmask 须连续 1 位）、
   POST /network/reset（getenv_default 恢复出厂）——全部 setenv+saveenv，
   与 /env/set 同族 400 text/plain 错误；/network/set 加入小表单捕获集
   （boundary 提取白名单，否则 multipart 解析全空）。WEBENV 58→108 检查。
5. **假完成（main.js + fsdata 重生成）**：/result 成功不再显示 done 态
   （title/hint 保持 in_progress，写入真相在 apply 面板进度条）；
   `flashing.title.done/hint.done/hint.continue/msg.continue` 中英文案改真实语义；
   hintContinue 死引用清除。fsdata sha256=**a96176be9a66934a…**。
6. **回归**：run.sh 全绿 exit 0——WEBENV 108/0、FOREGROUND 235/0、SERVICE 235/0、
   P5-2C 165/0、TIME_WAIT 38/0、WEB TIME_WAIT 136/0、FSDATA 68/0、BACKUP 40/0、
   UBOOT 79/0、EMMC 67/0、UPLOAD 45/0；双 sanitized 绿；无编译警告。
   新增工程守则：**POST 表单端点必须同步加入 pa220_web_upload_start 的
   小表单捕获集，否则 boundary 不提取、字段全空**（v25 we-11 教训）；
   **netmask 校验不得套主机地址 class 守卫**（255.x.x.x 是合法掩码）。
7. **发布**：首派 run 47094221796 构建成功但 publish 推送与文档提交 race
   失败（PUSHERR，构建产物无谱系不采用）；重派 **run 47095841912 GREEN**
   （基于 16240d5d），publish **40882218**；BIN sha16=**38d923cb8f4e9b35** /
   **0x178188** / 1,540,488 B / crc32 **623970ec**（+3,648 B vs v24 =
   network 端点 + erase/replay + fsdata 文案）。新守则：**CI 运行期间不得
   向分支追加提交**（publish 步骤按派发时 tip 推送，中途加提交必 race）。

## v26 —— v25 设备复测两缺陷（写速度依旧 ~48KB/s / uboot 页 armed 后 0 apply）

### 输入：v25 设备复测裁定"只修好了 network" + HAR 192.168.1.1_v25.har（123 条）

用户烧 v25（38d923cb）复测：network set/reset ✓、erase 行出现 ✓
（`mmc region erase lba=8004032 sectors=94520`）；**速度 ✗**——/mmc/apply 35×200，
wait≈2652ms t=78.51–174.67，仍 ~2.65s/128KiB（≈17 分钟/48MiB）；**uboot 页 ✗**——
/uboot/plan 22×200 armed（t=0–23s，confirm=APPLY-623970ec×2），**0 次 /uboot/apply**。
upload：t=4.65（≈1.5MB uboot.bin）+ t=34.84（48MB，35.6s）；/result t=7.45（uboot
armed）+ t=74.94（mmc success part3）。

### 根因取证

**② uboot 页不写（页面缺陷，定调）**：uboot.html `pollPlan` armed 分支只
`showPanel(j.info)`——写循环唯一入口是按钮 click。v22 的一键"armed 即自动开写"
只落在 firmware.html（/mmc/plan 路径），uboot 页从未获得同等语义。字段名不匹配
候选**排除**：`pa220_web_uboot_json`（cmd_pa220_web.c）install 对象
manifest/mode=target_flash=spi/window_base/window_size/erase_blocks/chunk/
payload_offset/payload_size/payload_crc/ram_crc/applied/confirm 与 JS 期望逐一
吻合；envelope `{"status":"success","info":{…}}` 在 /result 与 /uboot/plan 两
调用方一致。

**① 写速度（v25 归因被证伪）**：erase 已执行仍 2.65s/块 → "未擦除触发读-擦-编"
归因不成立。设备驱动真源 pa220-openwrt@801717ba `drivers/mmc/octeon_mmc.c`：
- `mmc_bwrite`(L1454)：`((ulong)src)&7` 非 8 对齐 → 4096 栈缓冲**逐扇区 bounce**；
  对齐 → b_max=8191（CONFIG_SYS_MMC_MAX_BLK_COUNT）分块直通；
- `mmc_write`(L1112)：switch_dev→CMD13 ready 轮询→cvmx_ptr_to_phys→
  `mmc_start_dma(true)` NDF DMA（CN70xx use_ndf=1）→完成轮询→dma_pend 重试≤3；
  NDF/EMM DMA size 字段 20 位（≤~1MiB-1 字节/次）；
- bounce 假设桌面不可证实：install_base=upload_base（L2310 reserve_ram，
  loadaddr 默认 0x21000000，octeon_pa220.h:131）均 8 对齐 → v26 改为**判别式**
  （对齐 staging + 计时插桩，让设备会话自己回答）；
- 卡 erase group=0x400=1024 扇区（v25 会话 "erase group is 0x400"），
  `mmc_berase` 把范围向外 snap 到组界（v25 串口 "The erase range would be
  changed to 0x7a2000~0x7b93ff"）→ 首组前缀含 part2 尾部 448 扇区 collateral。

### 修复（本轮 commit，全套件绿）

1. **cmd_pa220_web.c 写路径**：
   - `PA220_WEB_MMC_CHUNK_SECTORS` 256u→**1024u**（512KiB；写调用 370→93 次。
     1MiB 否决：按 2.65s/128KiB 外推最坏块 ~22s，逼近 30s TCP idle guard）；
   - `pa220_web_mmc_stage` **512KiB 8 字节对齐 union**：整块 memcpy+尾零填充→
     **单次 block_write**（消逐扇区 bounce 路径）；
   - `PA220_WEB_MMC_ERASE_GROUP_SECTORS` **1024u**：按卡实际组界；
   - **collateral 保护**：擦除前 `block_read` 存组前缀（≤448 扇区，
     `pa220_web_mmc_head_save` 512KiB union）到 RAM；save 失败→erase_skip=1
     **跳过擦除**（退回覆写写，宁慢不毁）；verified 后 `block_write` 写回
     （成功清 head_saved / 失败打 FAILED）——消除 v25 起擦除组 snap 对 part2
     尾部 448 扇区的数据破坏；
   - **计时插桩**：erase `%ums`、每块 `[web] mmc apply off=… chunk=… lba=…
     write=%ums verify=%ums [final]`——write 降至几十 ms=v25 慢因是未对齐
     逐扇区路径（修复成立）；仍秒级=卡 program 路径本身（继续深挖）；
   - 旧 512B `pa220_web_mmc_sector` bounce 缓冲删除（无使用）。
2. **uboot.html（fsdata 重生成 sha256=e7e0aa41…）**：pollPlan armed 且
   `!applyState.finished` → `applyChunks()` 自动开写（对齐 firmware.html v22/v25
   语义）；showPanel 内新计划重置 `finished=false`（SPI 升级不重启，同会话可
   链式上传，旧 finished 标志不得阻塞新计划）；按钮保留为手动回退。
   showPanel 静态守卫未动（v25 裁定）。
3. **host EMMC 套件重建**（67→73 检查）：镜像 320KiB→**1280KiB**（3 chunk：
   512+512+256KiB；mc_upload wire 缓冲与 emmc_sink 同步扩容）；假设备窗口向
   下扩一个擦除组（95040 扇区）；erase 假设备**复刻 snap 语义**（向外取整到
   1024 扇区组界，v25 串口实证）；新断言：组前缀 229,376B 擦后**逐字节恢复**
   （无 0xff 残留）、payload 尾后组内 64 扇区 0xff（snap 上界内未写区）、
   chunk_bytes=524288 / payload_size=1310720 / written+next_offset 序列、
   OOB 探针改 0x140000（=payload_size，恰在界外）。
4. **回归**：run.sh exit 0 全绿——WEBENV 108/0、FOREGROUND PASS、SERVICE 235/0、
   P5-2C 165/0、TIME_WAIT 38/0、WEB TIME_WAIT 136/0、FSDATA 68/0、BACKUP 40/0、
   UBOOT 79/0、EMMC **73/0**、UPLOAD 45/0；无编译警告。
5. **谱系**：代码 **3d557c7d** + 文档 7765cec5；P5-2C OCTEON **run 47136089174
   GREEN**（host 回归→SDK→RAM 构建→PRODUCT 构建全步 success），publish
   **bbc5607a**；BIN sha16=**aa960d72dc34a57a** / **0x178488** / 1,541,256 B /
   crc32 **4f8abc1d**（+768 B vs v25 = staging/collateral/插桩 + uboot.html
   自动开写 + EMMC 套件扩容）。

**判别表（下一轮设备会话）**：
| write= 字段 | 结论 | 下一步 |
|---|---|---|
| 几十~几百 ms | v25 慢因=未对齐逐扇区写路径，修复成立 | 收速度数据，走 part3 闭环 |
| 仍 ~10s+/512KiB | 卡 program 路径本身慢 | 深挖 mmc_write busy 轮询/卡 HS 模式/DDR |

## v26b —— v26 设备复测：缺陷①确认修复，缺陷②根因深挖与修复

**设备复测证据**（2026-12-04，`reports/pa220/K8/evidence/com16_v26.log` +
`192.168.1.1_v26.har`）：

1. **缺陷①（写速度）：确认修复。** eMMC 48MiB 镜像 93 块全部走完
   （92×512KiB + 尾 159,608B），每块 `write=14~15ms verify=16~17ms`
   （≈35MB/s；v25 为 2.65s/128KiB ≈ 48KB/s）。erase 110ms；
   `mmc head collateral saved lba=8003584 sectors=448` → verified 后
   `mmc head collateral restored`；`mmc region verified crc=5b58e78e`；
   尾后 `replay done -- plan already complete`。判别式结论：v25 慢因=
   未对齐逐扇区 bounce 路径，512KiB 对齐 staging 修复成立。
2. **缺陷②（uboot 页）：v26 未修好。** HAR：`/uboot/plan` 139 次
   （12×not_armed 86B + 127×armed 410B），`/uboot/apply` **127 次全部
   confirm 为空被拒**，0 次成功写入；串口同步 127 条
   `confirm_mismatch`。请求体逐条核对：confirm 字段恒为空、offset 恒 0x0，
   与 armed 轮询 1:1 交替——页面每轮都重触发 applyChunks 且 token 为空。

**根因（v26 复查漏掉的运行时缺陷）**：`uboot.html` 的
`<body onload="appInit('uboot')">` 触发 main.js 重渲染
`document.body.innerHTML`，**静态 `#ubootApply` 面板被销毁**——v24 在
firmware.html 用 `ensureApplyPanel()` 修过的同款缺陷，uboot 页从未修。
面板缺失 → `showPanel()` 首句 `if (!panel) return` 提前返回 → token 永不
赋值 → `pollPlan` 每次武装轮询重触发 `applyChunks()` 发空 confirm。
v26 页面逻辑在隔离复查与 host 套件下均正确，但 host 套件不覆盖 main.js
的运行时重渲染，jsdom 仿真才复现。

**修复（v26b，uboot.html + fsdata 重生成 sha256=c4bbc907…）**：
1. `ensureApplyPanel()`：面板缺失时在 live DOM（`.main`/body）重建
   `#ubootApply` 全套元素并重绑按钮（照 firmware.html v24 同款）；
2. token/windowSize 在面板检查**之前**落位（面板缺失也不丢 token）；
3. `applyChunks(token)` 显式传 token + 空 token 守卫（拒绝空发，
   空发只可能来自页面缺陷，服务端拒绝只会刷串口）；
4. `PAGE_VERSION="v26b"`：计划行显示 `[page v26b]`，设备取证可直接
   核对运行的页面版本。

**仿真验证**（新增 `tests/host/browser-sim/uboot-sim.js`，jsdom 驱动真实
uboot.html + mock server 的 /uboot/plan、/uboot/apply 契约）：armed 后自动
开写，24/24 块走完，服务端收到的 confirm 全为 `APPLY-4f8abc1d`
（0 空 0 错），面板 `[page v26b]`、状态 "U-Boot written and verified"。
同时修复 mock-server.js 的 `const path` 重复声明（该文件此前无法启动）。
**待办**：v26b 已构建发布——CI **47246377594 GREEN**，publish **5089d0a1**，
BIN **48af5f653874fb41… / 1,542,184 (0x178828) / crc32 50ecafa**（+928 B vs v26）。
烧录后设备复测；烧前硬刷新页面确认 `[page v26b]`。

## v27 —— 长期 UI 约束落地（用户 2026-12-04 裁定，v27 起生效）

**输入**：用户裁定两条**长期 UI 约束**（适用 /uboot.html、/firmware.html
及后续新增页面），并批准 v26 线告一段落、进入 v27 落实：

1. **任何页面不得使用额外进度条**；刷写进度显示一律用 **uBootKit 圆形
   进度**（`.bar-circle` + `--percent` CSS 变量，见 main.js
   FileUploadComponent / updateProgress，CSS 见 style.css 的
   `.bar-circle`/`::before`/`::after`）。
2. **/uboot.html 去掉升级功能**（确认门禁、应用按钮、线性进度条），
   **沿用 uBootKit 页面逻辑**（统一上传管理器、armed 自动开写、圆形
   进度）。服务端 /uboot/plan + /uboot/apply 契约不变。

**改动**（commit cc366bf2，重生成 fsdata sha256=0b59016e…）：

- **firmware.html**（三处）：静态标记、ensureApplyPanel 重建字符串中的
  线性条（`backup-progress-bar-wrapper`/`mmcBarFill`）→ 圆形进度
  `mmcBarCircle`（`.bar-circle` + `--percent: 0`，配 `progress-status`
  文本）；applyChunks 中 `$("mmcBarFill").style.width = pct+"%"` →
  `$("mmcBarCircle").style.setProperty("--percent", pct)`。
- **uboot.html**：静态 #ubootApply 面板删除确认门禁输入、应用按钮、
  线性条，改为计划信息 + 圆形进度（`ubootBarCircle`）+ 进度文本 +
  状态；删除 `onApplyClick`（无按钮可绑）；`ensureApplyPanel` 重建
  字符串同步精简；`showPanel` 删除 `ubootConfirm` 预填（token 不再
  展示/转录，页面不再承担门禁）；`pollPlan` 非 armed 分支的面板隐藏
  逻辑简化（不再判 `ubootConfirm`）；`applyChunks` 的
  `$("ubootBarFill").style.width` → `$("ubootBarCircle").style
  .setProperty("--percent", pct)`；`PAGE_VERSION` 版本标记随升级
  功能一并清理（计划行不再带 `[page …]`）。
- **uboot-sim 探针**：改为验证圆形进度元素存在（`bar_circle=YES`）、
  `confirm_input=removed`，断言适配新页面。

**验证**：host 全回归 8 套件 PASS（FSDATA 68 checks、UBOOT 79、
EMMC 73、WEBENV 108、BACKUP 40、UPLOAD 45 等 0 失败）；browser-sim
uboot-sim PASS（armed 后 24/24 块自动开写、0 空 0 错、
`bar_circle=YES`、`confirm_input=removed`），mmc 仿真走通（142 次
apply）。

**发布**：~~CI 构建需先合并 PR #1（将 pa220-p5-2c-octeon.yml 引入
main，解决 workflow_dispatch 422——该 workflow 只在 arena 分支，
GitHub 只为默认分支上的 workflow 注册触发器）。合并后对 arena 分支
workflow_dispatch 触发构建与 BIN 发布，谱系回填后更新本节。~~

> 2026-12-04 更正：上面这段已过时。现行规则是**不合并 PR #1**；构建用
> `gh workflow run pa220-p5-2c-octeon.yml -R sdzbzyh/uboot-qsdk12.5-build --ref <分支>`
> 直接触发（见根目录 AGENTS.md「分支与发布」）。

v27 未单独构建，随 c82f981e 在 run 47287839435 中首次构建（固件 ef321026）。

## v28b —— 删除 cdt，移除 ptable 直接写盘（用户 2026-12-04 决定）

**输入**：v28（1bf96c92）新增 initramfs / ptable / cdt 三条上传流程，审查后判定不可烧录：
- **cdt**：在 `/result` 当场擦写 SPI 0x400000。PA-220 上没有任何代码读取这个地址，功能无效，还多一次 SPI 持久化写入。
- **ptable**：在 `/result` 当场把整个上传文件从 eMMC LBA 0 写下去，没有 plan → 令牌 → apply → 回读校验，文件一大就会覆盖 part2（LBA 3968 起的回滚通道）。

**改动**（v28 未单独构建，v28b 是 v28 之后第一个候选构建）：
- `cmd_pa220_web.c`：删除 `PA220_WEB_CDT_BASE/CHUNK`、`pa220_web_build_cdt_result`、`pa220_web_build_ptable_result`（连同 reader）及其分派；删除 `/upload` 里把 MBR/GPT 判成 ptable（3）、把 FDT 判成 cdt（4）的分类。`/result` 在图像解析之前直接拒绝上传类型 `ptable` / `cdt`（`"upload type not supported"`，串口 `[web] result refused: upload type … unsupported`），这样即使把可解析的镜像挂在这两个字段名下提交，也到不了其他规划器。
- 页面：删除 `cdt.html`、`ptable.html`，以及 main.js 侧边栏里的两个条目（v28 加的）和 generate-pa220-fsdata.py ASSET_MAP 里的两个条目。main.js 的路由表、uploadConfig、i18n 里的 cdt/ptable 是 uBootKit 原版内容，保留不动。
- `pa220_fsdata.c` 已重新生成，sha256 `bbf42142bcd55470…`。
- 测试：`test_ptable_cdt.c` 改名为 `test_ptable_reject.c`（run.sh 同步）。断言：合法 MBR 和非法表挂在 `ptable` 下都被 `/result` 拒绝，eMMC block_write 计数为 0（任何 LBA 都算），不触发重启；合法 FDT 挂在 `cdt` 下同样被拒，SPI 擦/写计数为 0。共 21 checks。
- initramfs（只在内存中引导）不动。
- 遗留：`http_handler.c` 里 `upload_image==3/4` 输出 `"ptable"`/`"cdt"` 的两个分支已成死代码。AGENTS.md 规定后端只改 cmd_pa220_web.c，所以没删，不影响行为。

**验证**：本机跑 pa220-p5-2c-octeon.yml 的全部 8 组测试，全部通过（http-lifecycle 含 FSDATA 73 checks 和 ptable-reject 21 checks；service-sanitized、timewait-sanitized、dhcpd-core、dhcpd-adapter、command-dispatch、cli-hooks、ubootenter）。改动文件编译零警告。

**发布**：待用户把本分支快进到主线后触发构建，设备未验证。分区功能改由 P3 在装机流程里实现（设计见 reports/pa220/K9/REPARTITION-DESIGN，待写）。

## v28c —— 刷写页面按 uBootKit 原版重做 + 全页面审查修复（用户 2026-12-04 要求）

**方法**：新增 `tests/host/web-emu/`：把真实后端 cmd_pa220_web.c 接到真实 socket 上（假 eMMC/SPI/env/MAC），用无头 Chromium 逐页截图，并和上游 uBootKit（chenxin527 @ 9ce31573，同一套后端）并排对比；脚本点击每个按钮、跑完整的“上传 → 更新 / 更新并重启”流程。见该目录 README。

**发现的问题和修复**：
1. **刷写显示（firmware / uboot 页）**：main.js `render()` 会替换整个 body，原页面里的静态面板全部被销毁。页面脚本每秒轮询 plan，只要 plan 已武装就**自动开始写入**，并把 `#mmcApply` / `#ubootApply` 面板（另一个圆形进度、"Plan armed — window [page v26b]…" 文字）追加到 `.main` 底部，即原版卡片之外。完成后标题一直停在“正在刷写”，从不显示完成态。
   - 修复：三个上传页改成和上游 `upload_html_handler` 一样的空壳（head + `<body onload='appInit("…")'>`）。新增 `apply.js`（ASSET_MAP 已登记），只包装 FileUploadComponent 的 `continue` / `showSuccess` 两个方法：`/result` 返回已武装的 install 后，在**原版卡片内**跑 plan → 令牌 → apply → 每块回读的循环。进度用卡片自带的 `#uploadProgress` 圆环（`#bar-circle --percent`），`#progressStatus` 显示 MiB。结束后按原版显示：`flashing.title.done` 加 `flashing.hint.done` 和转圈（重启），或者 `flashing.hint.continue` 加 `#resultSuccess`（不重启）。失败时进入 `#errorArea`。写入只能由用户点击触发，页面加载和轮询都不会触发。
   - main.js：`continue()` 恢复成上游原文；`flashing.*` 四个文案（中英）恢复上游原文；删除已不再使用的 `uboot.apply.*` 9 个键（中英共 18 行）。现在 i18n 键集合与上游完全一致。与上游剩余的差异只有：侧边栏、reboot 用 POST、上传 status 0 时重试一次、备份 partTypes 增加 spi。
2. **U-Boot“更新并重启”不会重启**：`/result` 忽略了 `auto_reboot`。修复：U-Boot 分支记录 `apply_reboot`，最后一块整窗 CRC 通过后才置 `reboot_pending`（和 eMMC 写入同一套约定）；done-replay 不会再次重启。测试 ub-11b。
3. **加载 Initramfs 完全不能用**：
   - 只接受 gzip/cpio，拒绝了项目实际提供的 OpenWrt initramfs-kernel（ELF64 大端 MIPS，`bootoctlinux` 加载的正是 ELF）；
   - 启动命令被拼成 `0x… bootoctlinux …`，地址在前，不是可执行的命令。
   - 修复：同时接受 MIPS 大端 ELF；命令改为设备验证过的 `bootoctlinux <loadaddr> numcores=4 endbootargs mem=0`。测试 ir-8（ELF64 MIPS）和 ir-9（x86 ELF 仍被拒）；原有断言改为检查 `bootoctlinux 0x` 前缀。
4. **环境变量页的“添加”和“删除”**：`/env/list` 把未设置的可编辑变量也列成空行。结果“添加”任何允许的变量名都提示“已存在”，“删除”空行返回 400 `variable is not set`。修复：和上游 printenv 一样只列出已设置的变量（we-1 已更新）。
5. **网页终端**（设备上大概率全部失效，未在设备上验证）：`/webterm/cmdlist` 用的是共享的 4 KiB 缓冲区，usage 也没有转义；命令一多 JSON 就被截断，main.js 的 `response.json()` 抛异常，之后每条命令都提示 unknown command。修复：改用独立的 16 KiB 缓冲区，usage 走 `json_string` 转义，放不下的条目整条丢弃，保证 JSON 始终合法。测试 wm-4b / wm-4c（host 端的 linker_lists.h shim 改为允许测试注入命令表）。
6. **`pa220_web_json_string` 潜在 bug**：遇到控制字符时写成了 `n += json_append(...)`，而 json_append 返回的是新偏移，于是 n 翻倍，输出被破坏。改为 `n =`。（上面第 5 条的测试暴露了它。）
7. **`/index.html` 返回 404**：上游可以访问，main.js 也把它映射为 sysinfo。现在作为 `/` 的别名提供。

8. **part2 保护（设计 P3 时发现）**：手工 POST `/result` 带 `target=2` 会武装一次写到 LBA 3968（part2 起点）的写入。现在凡是和出厂 part2 范围 [3968, 8004032) 重叠的目标一律拒绝（`target overlaps protected part2`，串口 `[web] result refused: target pN overlaps factory part2`），什么都不武装。
9. **删除 v24 的只规划不写盘的 repartition 分支**：`mode=repartition` + `sizes` 会按一张**从未写入磁盘**的拟议分区表计算 LBA，并照样武装写入（`sizes=100,100` + `target=2` → LBA 204824，落在 part2 内部）。`pa220_web_build_repartition_table()` 和 `sizes` 字段已删除；`mode` 不是空也不是 `existing` 时拒绝（`install mode not supported`）。`/result` 响应里的 `"repartition":null` 保留（冻结契约）。重分区改由 P3 实现。
10. **`/api/storage` 一直是非法 JSON**：结尾写成了 `]}]`（应为 `]}}`），从 K5 起就是坏的。当时没有页面解析它，所以没发现；P3 的目标分区下拉框要用它。已修，加了测试。
11. **死代码**（用户 2026-12-04：“没有用的代码删掉”）：`http_handler.c` 里输出 `"ptable"` / `"cdt"` 的 `upload_image==3/4` 分支（v28b 之后已不可达）；`tests/host/browser-sim/`（v24 针对旧 firmware.html 的 jsdom 回放，页面已删，由 web-emu 取代）。
12. **模拟器分区表**改成出厂的 8 分区（p5–p8 逻辑分区，p7 是 swap）。之前写的是 p5 一个分区占到磁盘末尾，是错的。host 测试夹具本来就是对的。

**另外记录**：`tests/host/http_handler/`（只被旧的 p5-1d / p5-2b 工作流引用，不在 8 组之内）在 HEAD 上就有 30 个失败（用 git archive 取 HEAD 单独跑确认过，和本次改动无关），已过时。没有修，也没有删。

**审查中确认无问题的**：其余页面的静态布局与上游一致（只有配色不同）。所有按钮都有效果；“无效果”的几个分别是：打开文件选择框、聚焦输入框、切换主题属性、默认已全选。syslog 用长轮询，所以 networkidle 超时，上游也一样。

**验证**：本机 8 组测试全部通过（http-lifecycle 包括：UBOOT 92、initramfs 45、WEBENV 111、WEBTERM-MAC 67、FSDATA 73、ptable-reject 21、EMMC 73）。改动文件编译零警告（cli-hooks 那 6 条 missing-initializer 是原有的，来自它自己生成的测试代码）。在模拟器 + 无头 Chromium 上，中英文各跑了一遍完整流程，四种组合全部符合原版显示：U-Boot 更新、U-Boot 更新并重启（校验后复位 1 次）、固件更新（不复位）、固件更新并重启（校验后复位 1 次）。第 8–12 条之后又重跑了 8 组测试（UPLOAD 49/0），并在模拟器上复测：手工 POST 的 `target=2` / `mode=repartition` 被拒绝且 `/mmc/plan` 为 not_armed，默认目标仍为 p3（LBA 8004032，令牌 APPLY-5b58e78e）；浏览器跑固件更新并重启（中文）、U-Boot 更新（英文）均正常。initramfs 显示“启动成功”加转圈。fsdata 已重新生成，sha256 `34605c6c7d66022c…`。

**发布**：CI run 47356050909 构建 `714082f2` 成功，发布提交 `23e53002`。可烧录 BIN：sha256 `55178e5301618d94a40711a6cc08de4bb58ab9c464561e53d995a3cc4006479f`，1,545,672 B，crc32 `01b7df6c`（本机复算，与 CI 主 annotation 一致；离 SPI 窗口上限还有 27,192 B）。BIN 中可以找到 v28c 新增的串口 / 错误字符串。设备未验证。

## P3 —— 重分区与目标分区（2026-12-04，代码完成，未构建）

设计与完整记录见 `reports/pa220/K9/REPARTITION-DESIGN.md`（r3）。要点：
1. `POST /repart/plan`、`POST /repart/apply`：三种范围（R1 p3 之后 / R2 p2 之后 / R3 整盘从 LBA 2048，需 `allow_p2=1`）；新表叠加在实时盘上用 `pa220_partition_scan` 解析验证；令牌 `REPART-%08x`；EBR 从后往前写，LBA 0 最后写（提交点），逐扇区回读，写完重新扫描比对；GPT 只能走 R3 并清掉 LBA 1–33 和最后 33 扇区；同令牌重放只核对不重写。
2. `/result`：`set_bootcmd`（仅 ELF，最后一块校验通过后、自动重启前执行 setenv + saveenv + 读回；`bootcmd_state` 回报）；part2 保护改为按实时表判断。
3. 擦除修正：擦除终点向下对齐到 erase group 边界——以前终点未对齐时卡片会擦到下一个 group 边界，镜像接近占满分区时会擦掉下一个分区开头最多 1023 扇区。镜像内没有完整 group 时不擦除。
4. `/api/storage`：新增 `p2_protected`、`image_sectors`、`image_bootable`。
5. 页面：apply.js 在 firmware 卡片内渲染安装选项；main.js 未改。
6. 测试：`test_repart.c`（78 项）；`test_emmc.c` 按新擦除规则更新并加 bootcmd 断言（77 项）；模拟器改为真实 MBR/EBR + group 擦除；`audit/repart.js` 中英文完整流程。
7. 体积估计：MIPS64 约增加 18–20 KB（v28c 余量 27,192 B），未验证，以 CI 窗口检查为准。
8. 构建（用户同意）：CI 47459398249 → bin sha256 `df548e47…`，1,561,576 B，stage2 五门全过，余量 11,288 B（旧窗口）。

## v29b —— SPI U-Boot 窗口扩大（2026-12-04，未构建）

用户：不需要为了窗口上限精简页面脚本，下一版在 U-Boot 升级前多擦除一点空间。
1. `PA220_WEB_UBOOT_WINDOW 0x200000`（0x250000..0x450000）。依据：两份 SPI dump 中 `[0x3D0000, 0xE00000)` 全为 0xFF；env 在 0xE00000；K7 反汇编表明 stage2 以 4 KiB 步进扫描起点到 0x600000，不限制镜像长度。
2. 以前后端**没有**检查 U-Boot 镜像是否越窗（擦除块数直接按镜像大小计算）。现在 `/result`（`too_large`，不武装）和 `/uboot/apply` 两处都检查；`test_uboot.c` ub-17（UBOOT 101 项）。
3. 备份页的 SPI 布局表（`u-boot/net/pa220_storage_uboot.c` custom 行）仍为 0x180000：按 AGENTS.md 只改 cmd_pa220_web.c，改它需要用户授权。

## R 阶段 —— 读写速度 + 整盘镜像写回（2026-12-05，未构建）

用户授权（2026-12-05）：可改 `tcp.h`/`tcp.c`/`pa220_storage_uboot.c`；写回页面放在备份页；不为 SPI 窗口精简页面脚本。

**R-a（提交 c6a010da）**
1. TCP 接收缓冲 `TCP_CORE_RX_CAPACITY` 4096 → 32768；通告窗口按缓冲剩余空间计算（`rx_head`/`rx_wnd_adv`），应用读走 ≥ 8 KiB 后在 `tcp_core_poll` 发窗口更新 ACK；缓冲惰性压缩。
2. 修复：在途段长度 `inflight_len` 是 u8，1460 被截成 180，重传时只发 180 字节 → 丢包后连接卡死。改为 u16。
3. 备份页 SPI 布局表 custom 行 0x180000 → 0x200000（`pa220_storage_uboot.c` + 模拟器）。
4. 测试：`test_http_lifecycle.c` 场景 30–32（窗口通告、窗口更新、整段重传长度）。模拟器 48 MB 上传 1.16 s → 1.146 s（回环上看不出差别，设备速度未验证）。

**R-b（本次）整盘写回**：协议、规则与测试见 `reports/pa220/K9/REPARTITION-DESIGN.md` §8。
1. 后端：`/restore/plan`、`/restore/segment`、`/restore/zero`（16 MiB 原始段，CRC32，按 group 擦除，512 KiB 块写入 + 回读，全零块跳过，第 0 段最后、LBA 0 最后，续传，GPT→MBR 清尾）。表单新增 `length` 字段。
2. 页面：`backup.html` 新卡片 + `restore.js`（新资产，fsdata 已重新生成）；main.js 未改。
3. 测试：`test_restore.c`（RESTORE 37/0，已入 `run.sh`）；`audit/restore.js`（中英文：中断 + 续传 + 盘上 CRC 一致）；模拟器新增调试路由 `GET /__emu/mmc-crc`（只存在于模拟器）。8 组测试全部通过，gnu89 零警告。

**v30 构建（用户 2026-12-05 同意）**：CI run 47463718481 构建 `6d58def9` 成功，发布提交 `ba7e94e5`。PRODUCT BIN sha256 `d62c55d08289a0c2f0fee57b713d01b63f2d1724e206153836d9b971439d1c68`，1,575,912 B（0x180BE8），hcrc 0xc600b52f / dcrc 0xeaf95bdf，stage2 五门全过；BIN 内含 `/restore/plan`、`RESTORE-%08x`、`too_large` 字符串。比 v29 增加 14,336 B；超过旧窗口 0x180000 共 3,048 B，新窗口 0x200000 余 521,240 B。
烧录注意：设备上的 v28c 后端不检查窗口（按镜像长度逐个 64 KiB 擦除 / 写入，代码核对 714082f2），从 v28c 的 U-Boot 页刷 v30 会写到 0x3E0000，[0x3D0000, 0x3E0000) 在两份 SPI dump 中为 0xFF；设备上未验证。kermit 救援命令见 HANDOVER §9（`sf erase 0x250000 0x200000`）。

## v31 —— 分区名、MAC、网页终端、logo/页脚、备份测速（2026-12-05，未构建）
用户 2026-12-05 提出 6 项 + 授权改任何需要的文件。全部 8 组测试通过，gnu89 零警告，fsdata 已重新生成，模拟器 + 无头 Chromium 已验证页面。

1. **网页终端无响应（根因已定位，设备上未验证）**：补丁 0009 在 `cmd_call` 里挂了 `pa220_maintenance_command_begin/end`，CLI 模式下每条命令前停掉 web 服务、命令后再启动。网页终端的命令本身就是在 web 请求处理函数里经 `run_command → cmd_call` 执行的，于是服务（连同当前连接）在请求中途被拆掉，响应永远发不出去，页面停在“执行中…”；停/启服务的串口提示又被 capture 吞掉，所以串口也没输出。修复：`pa220_web_webterm_inline` 标志，网页终端执行期间 begin/end 只计深度、不停不启服务（`test_service_lifecycle.c` 新增用例）。另外网页终端拒绝会接管网络 / 离开 U-Boot / 等待控制台输入的命令（ping、tftp*、dhcp、nfs、pa220、reset、boot*、go、run、mm、nm、loop、editenv 等，只检查“命令位置”的词，按 U-Boot 的唯一前缀规则解析，参数里的同名词不受影响），返回说明文字；串口每条命令打 `[web] webterm exec: <cmd>` 和 `rc=… output=… bytes`。
2. **GD_FLG_CAPTURE 撞位**：补丁 0017 用的 0x02000 与 Octeon 的 `GD_FLG_DDR0_CLK_INITIALIZED` 相同（`arch/mips/include/asm/global_data.h`）；若该位在启动时被置位，putc/puts 会把全部控制台输出导进 capture（无缓冲时直接丢弃），且每次 capture 结束都会清掉 DDR0 标志。改为 0x10000000（通用 0x1–0x80、Octeon 0x1000–0x8000000 之外，已核对两份头文件）。
3. **MAC 页不能编辑**：原版行为——输入框默认 disabled（光标是禁止符号），要先点卡片底部的“修改”；设备上 16 行 MAC 把按钮推到了很下面。更严重的是语义错误：EEPROM TLV 第 4 类元组只存“基址 + 数量”（出厂 08:30:6b:e1:be:00 / 255），原版页面把 16 行都做成可编辑，保存时后端只取第一行，其余修改静默丢弃，并且把**列表长度 16 当成数量写回，255 会被截成 16**；派生地址只加最后一个字节、不进位。修复：
   - 后端 `/mac/info` 增加 `count`（真实值）和 `base`；派生地址按 48 位整数加（进位）；`/mac/set` 新增可选字段 `mac_count`（1–255），不带时保留现有数量；拒绝组播 / 全零基址；写入后用 `octeon_tlv_get_tuple_addr` 回读（校验和已由读取函数验证），一致才更新 `gd->arch.mac_desc`。
   - 页面脚本 `mac-eeprom.js`：点“修改”后只有 MAC1（基址）和新增的“数量”行可编辑，MAC2 起只读并随 MAC1 实时推导；保存发送基址 + 数量；保存后提示“已写入 EEPROM 并回读校验通过”。
4. **分区名**：新函数 `pa220_partition_label/names`（`pa220_partition.c`）读 ext2/3/4 卷标（超级块 +0x38 魔数 0xEF53，+0x78 卷标）、swap 卷标（0x41C，签名 SWAPSPACE2 在 4086）、GPT 名；只保留 `[A-Za-z0-9._-]`；无卷标、重名或形如 partN 的一律回落 `partN`。`/sysinfo` 的 MMC 行名字改成卷标并带 `index`（首页分区表、备份页下拉、备份文件名 `MMC_<卷标>` 随之变化）；`/backup` 的 `mmc:partN` 仍可用（别名）。`/api/storage`、`/repart/plan` 和 `/restore/plan` 的 current 表、写回完成后的表都带 `label`，安装 / 重分区 / 写回页面显示 “p5 · pancfg”。`HTTP_HANDLER_PART_NAME_MAX` 12 → 20。快照缓存修复：SPI 仍每次开机探测一次，MMC 表在 eMMC 安装 / 重分区 / 整盘写回后由 `http_handler_storage_invalidate()` 作废并重扫（以前整次开机只扫一次，重分区后首页仍显示旧表）。按用户 `block info` 预期：p1 maint、p2 sysroot0、p3 part3（现为 initramfs 原始镜像）、p5 pancfg、p6 panrepo、p7 part7（swap 无卷标）、p8 panlogs。
5. **logo / 页脚**：见 AGENTS.md main.js 条目。
6. **备份速度**：MMC 备份以前每 8 KiB 发 16 次单扇区读；改为 32 KiB 缓冲 + 一次多块读（非对齐头尾仍走 512 B 弹跳）。串口在全部数据进入 TCP 发送环后打印 `[web] backup sent: N bytes in T ms (X KiB/s; storage read R ms)`，用于区分存储读和网络发送。TX 侧（8 段 × 1460 在途）尚未调，等用户的抓包 / curl 数据再定。
- 测试增量：WEBTERM-MAC 89 → 137 项；EMMC 77 → 90（卷标）；BACKUP 40 → 42（卷标别名）；服务生命周期新增 inline 用例；RESTORE/UPLOAD 断言更新为带 label 的 JSON。模拟器磁盘写入了与设备相同的卷标。

## v32 —— 备份发送改滑动窗口（2026-12-05，未构建）
- v31 实测（64 MiB raw:mmc）：72.3 s，928,801 B/s，**比 v30 的 1,355,600 B/s 更慢**；串口 `backup sent: 67108864 bytes in 71686 ms (914 KiB/s; storage read 2202 ms)`。读盘只占 3%，瓶颈已转到发送。抓包：PC ACK RTT 平均 0.1 ms → 3.4 ms，>2 ms 停顿 4,543 次。
- 根因：`pa220_web_service_tx()` 开头 `if (pending) return;`，而 `pending` 在环里**任一**段未确认时都为 1 → 8 槽环退化成“发 8 段、等全部确认、再发 8 段”。v30 的 8 KiB 块 = 6 段（偶数），Windows 立即 ACK；v31 的 32 KiB 块尾部是 7 段（奇数）一组，最后一段要等 Windows 延迟 ACK，所以更慢。
- 修复：有待写数据且环有空槽时，即使有未确认段也继续发送（`pa220_web_tx_has_data()`）；数据全部写完后仍等全部确认，完成 / 串口测速 / FIN / 复位逻辑的“全部已确认”前提不变（测速行现在是全部确认后才打印）。TCP 核心未改，INFLIGHT_MAX 仍为 8。
- 测试：`test_backup.c` bk-14 —— 对端每次只确认最老的 1460 字节（故意不按段对齐），断言设备在有未确认数据时继续发送（`bk_sliding_seen > 8`）、64 KiB 正文逐字节一致、FIN 正常。把旧的门控放回去时 bk-14 失败，修复后通过；8 组全部通过，gnu89 零警告。
- 若 v32 实测仍不够快，下一步候选：INFLIGHT_MAX 8 → 16/32（需同步 test_http_lifecycle）；读盘与发送重叠。
- **U-Boot 写入（用户 2026-12-05 同意并入 v32）**：
  - 原作者驱动把 W25Q128BV 标为 SECT_4K（`sf_probe.c`），`sf->erase()` 每 64 KiB 发 16 次 4 KiB 扇区擦除（0x20）。新 `pa220_web_spi_erase_block()` 在“64 KiB 扇区 + 驱动为 0x20/4096 + 块对齐”时临时改成一次 64 KiB 块擦除（0xD8），之后恢复驱动字段；擦除超时 5 s（`SPI_FLASH_PAGE_ERASE_TIMEOUT`）覆盖块擦除最大值。按手册典型值估算 25 块从约 18–23 s 降到约 9 s（未实测）。
  - `spi_flash_probe()` 每次调用都 malloc 新 slave + flash 结构且不释放，并打印 “SF: Detected …”；v31 每块调用一次。现在设备端只探测一次并缓存（`pa220_web_spi_handle`），备份导出共用同一句柄。
  - 新串口汇总：`[web] uboot written: N bytes in T ms (erase E ms, write W ms, verify V ms)`（最终整窗校验通过后打印）。
  - 测试：host 假 flash 改为模拟真实驱动（sector 64 KiB、erase 0x20/4096，按 erase_size 校验对齐）；ub-8a 断言每块一次 0xD8/64 KiB 擦除且驱动字段恢复（UBOOT 106 项）。host 的 `spi_flash.h` 垫片加了 `erase_cmd`。
- 串口输出精简：用户同意放到功能定型后统一做（默认只留关键事件 + 环境变量 `pa220_web_log` 0/1/2 开关），尚未实施。

## v33 —— CLI 空闲轮询收包 + 表驱动 CRC + eMMC 写入提速 + 硬盘 bootcmd（2026-12-05，CI 47490645992，sha256 771feef9…）
- v32 实测：备份 64 MiB 28.3 s，**2,367,691 B/s**（v30 的 1.75 倍、v31 的 2.5 倍）；串口 `backup sent: … 27780 ms (2359 KiB/s; storage read 2218 ms)`；PC ACK RTT 0.09 ms；设备数据包平均间隔 0.59 ms。U-Boot 写入 `1588008 bytes in 14188 ms (erase 4585, write 3306, verify 2266)`，SF: Detected 只剩一次。
- 根因 1（收包上限）：补丁 0009 的 `pa220_console_idle()` 每次只收**一帧**（POW no-wait），然后**无条件** `udelay(1000)` → 每毫秒最多处理一帧。备份：每个 Windows ACK（每 2 段）放出 2 段 → 0.59 ms/段 ≈ 2.4 MB/s，与实测吻合。上传同理：每毫秒一个数据段 ≈ 1.4 MB/s（历来约 1.3 MB/s）。修复：`pa220_maintenance_poll()` 循环收完队列（每次最多 64 帧，`PA220_WEB_POLL_BUDGET`），返回处理帧数；0009 改为只有队列为空时才 `udelay(1000)`。串口输入仍优先（调用方每轮先 tstc()）。`pa220_web_poll_once()` 返回收到的帧数。
- 根因 2（U-Boot 写入的约 4 s 额外开销）：CRC32 是逐位实现（每字节 8 次移位异或），每个 apply 请求都对整个 1.5 MiB RAM 镜像算两遍（`pa220_image_parse` 一遍、“RAM image changed” 检查一遍），25 个请求。改为 256 项查表（`pa220_web_crc32`、`pa220_image.c crc32_ieee`），与 zlib 结果一致（随机 1 MB + 分段链式对比已验证）。
- 测试：test_service_lifecycle 新增排空 / 空队列 / 预算上限用例（249 项）；8 组全部通过，gnu89 零警告；补丁 0009 对原版 main.c `git apply --check` 通过。
- 预期（未实测）：备份和上传不再受每毫秒一帧限制；U-Boot 写入减少约 3–4 s。

### v33 第二部分 —— eMMC 写入提速 + 硬盘固件 bootcmd
- 用户 v32 串口日志：48,394,104 B 的 initramfs 写到 p3，93 个 512 KiB 请求，卡端每块写 / 校验约 0–16 ms，但每个 `/mmc/apply` 请求都先 `pa220_image_parse()` 再对**整个 48 MiB** 算一遍 CRC（93 次，每次 48 MiB）。U-Boot 写入同样每块重算 1.5 MiB 两遍。
- 修复：apply 不再逐块解析 / 整体 CRC。整体 CRC 只在 `/result` 布置计划时算一次（令牌 `APPLY-<crc>`）。安全性改由以下保证：
  - 任何会覆盖 RAM 加载区的上传（`/upload`、`/webterm/upload`、`/restore/segment`）在预留 RAM 时调用 `pa220_web_install_invalidate()`，撤销已布置的 U-Boot / eMMC 计划和待启动的 initramfs（原来 `/webterm/upload` 不撤销，是靠逐块 CRC 兜底）。
  - 每块写后读回，与 RAM 逐字节比较（不变）。
  - 最后一块读回整个区域算 CRC，必须等于布置时的 CRC（不变）。
- 硬盘固件 bootcmd：原版作者的 OpenWrt 安装方式（`pa220-install` / sysupgrade）是 p1 ext3 放 `/vmlinux.oct3-mp`，p2 ext4 根文件系统；作者 U-Boot 的 `CONFIG_BOOTCOMMAND` 就是 `ext2load mmc 0:1 … || ext2load … .bak; bootoctlinux …`。v32 只会生成 `mmc read <槽位> && bootoctlinux … mem=0`，非 ELF 镜像直接不设 bootcmd（“skipped”），所以硬盘系统永远启动不了。v33 的 `pa220_web_mmc_point_bootcmd()`：
  - ELF：`ext2load mmc 0:1 0x21000000 /vmlinux.oct3-mp || ext2load mmc 0:1 0x21000000 /vmlinux.oct3-mp.bak; bootoctlinux 0x21000000 numcores=4 endbootargs; mmc read 0x21000000 <lba> <扇区数> && bootoctlinux 0x21000000 numcores=4 endbootargs mem=0`（先硬盘系统，失败再启动刚写入的 ELF）。
  - 非 ELF：只有前半段（硬盘系统）。
  - 依据（已读源码）：本 U-Boot 的 hush 在 `&&`/`||` 短路后跳过直到下一个 `;` 的所有管道，所以必须用 `a || b; c` 的形式（`a || b && c` 在 a 成功时会连 c 一起跳过）；`bootoctlinux` 对非 ELF 返回 1，链条继续往下走。`bootcmd_value` 加大到 320。
  - 页面：bootcmd 复选框不再因非 ELF 被禁用，提示文字显示与后端相同的命令；删除 `pa220.boot.noelf` / `pa220.res.skipped`。
- OpenWrt `*-sysupgrade.tar`（ustar，首个成员 `sysupgrade-<board>/`）在 `/result` 被拒绝，提示“先启动 initramfs，再在里面运行 pa220-install 或 sysupgrade”（以前报 “uploaded image failed validation”）。
- 测试：test_emmc 新增 mc-10（布置后上传 → 旧令牌 not_armed；sysupgrade tar 被拒绝并给出提示），bootcmd 期望值更新；test_uboot 新增 ub-10b（写到一半时上传 → not_armed）。8 组全部通过，gnu89 零警告。
- 预期（未实测）：48 MiB 写入从“每块重算 48 MiB”降到只剩卡端写 / 校验 + 每块一次 TCP 连接。

## v34 —— 收尾：p3 系统适配、启动管理、擦除不越界、串口分级（2026-12-05，未构建）
清单见 `reports/pa220/WRAPUP-CHECKLIST.md`。用户 2026-12-05 决定：A4 做、A7 暂不做、启动管理放侧边栏页面、页面脚本叫 `bootmgr.js`、`pa220boot` 串口前缀用 `[boot]`、logo 原件移到 `assets/brand/panw/`、上机验证放最后。
- **B1 擦除不越界**：`/mmc/apply` 首块只擦完全落在目标内的擦除组（起点向上、终点向下对齐 0x400 扇区），删掉 p2 末尾的读出 / 写回（head collateral）和 `Caution!` 提示。出厂 p3（8004032）首个整组从 8004608 开始。
- **A1/A3 系统扫描**：`GET /api/systems`（`pa220_web_systems_*`），每个分区：ext 超级块（0xEF53，卷标、`64bit` 不可读标记）→ ext4load 读 `/boot/vmlinux.oct3-mp`、`/vmlinux.oct3-mp` 及 `.bak` 的头部 → 找 `CMDLINE:-root=/dev/mmcblk0p<d>`；否则看分区开头是不是 MIPS ELF（`elf_sectors`）。字段：index、label、start_lba、sectors、fs、readable、kernel、bak、elf_sectors、root、root_part、patchable、bootcmd、bootcmd_fix；顶层 `current`（当前 bootcmd）。先查魔数再挂载，避免原作者 ext4 代码在非 ext 分区上打印噪声。`/api/storage` 每个分区新增 `fs`。
- **A2 启动管理页**：`boot.html` + `bootmgr.js`（`boot.*` 中英文案），main.js 侧边栏在 Initramfs 之后加入口（`nav.boot`，pathMap `/boot.html`）。`POST /boot/plan`（target、fix_root）→ 令牌 `BOOT-%08x` + bootcmd；`POST /boot/apply`（confirm）→ setenv + saveenv + 读回（`verified:1`）。全局变量用 `bootsel_*`（`boot_*` 已被 initramfs 占用）。fsdata 符号去掉扩展名，`boot.js` 会和 `boot.html` 撞名 `fsdata_boot`，所以脚本叫 `bootmgr.js`。
- **A4 `pa220boot mmc 0:N [file]`**：文件 → `.bak` → 默认路径；加载后 `CMDLINE:-root=/dev/mmcblk0p<d>` 恰好一处时在 RAM 里把 d 改成 N；`bootoctlinux 0x21000000 numcores=4 endbootargs`。串口 `[boot]` 前缀。
- **A5 补丁 0019**：`CONFIG_BOOTCOMMAND` 追加 `; pa220boot mmc 0:3`（`git apply --check` 在 0012 前后两种顺序都通过）。
- **A6 安装页保护**：目标分区有文件系统时 apply.js 显示卷标并要求勾选 `pa220FsAck`，`/result` 带 `overwrite_fs=true`；后端无此标志时返回 `fs_present`（无 target 的默认 p3 同样检查）。
- **C 串口分级**：`pa220_web_log`（白名单内，可在环境变量页修改）0/1/2，`pa220_web_logf(level, …)`。0 = 关键事件和所有失败；1 = 擦除、分区表步骤、整区校验、网页终端、被拒请求 / 方法（20 处方法拒绝 + request rejected）；2 = 逐块 apply、restore 逐段、recv 回显、env restore 逐项、TCP 槽位（new SYN / stray segment）。未加前缀的 `pa220 web dhcpd:` / `pa220 maintenance:` / `pa220 web:` 统一改成 `[web] …`；启动横幅去掉过时的“five read-only URIs”，改为显示当前级别。syslog 缓冲（`http_handler_syslog_event`）不受影响。级别 0 的写入完成行：`[web] uboot written: N bytes in T ms (erase/write/verify), verified crc=…`、`[web] mmc written: N bytes at lba L in T ms, verified crc=…`（后者 v34 新增，原 `mmc region verified` / `uboot window verified` 并入）。
- **F**：`assets/pa220-fsdata/CMYK|RGB` → `assets/brand/panw/`（生成器只认 ASSET_MAP，fsdata 不变；main.js 注释路径更新后重新生成，sha256 `085f8e07…`）。
- 模拟器：p3 写入卷标 openwrt 的 ext4 超级块，`emu_ext_read` 伪造内核（`EMU_KERNEL_ROOT` 控制 root 分区号），可走通启动管理页。
- 测试：test_emmc v34 段（systems / boot plan / apply / fs_present / 擦除对齐，148 项）、test_fsdata 启动页（77 项）、test_webenv we-15（`pa220_web_log` 可编辑 + 级别解析，122 项）。8 组全部通过，gnu89 零警告。
- 未上机：全部 v34 内容（见清单 D）。

### v34b 修复 —— 启动管理页 “Failed to fetch” / “Failed to mount ext2 filesystem...”（2026-12-05，CI 47506607320，sha256 64579c7d…）
- 现象（v34 实机，T4）：`/boot.html` 显示 “Scanning partitions…” 之后变成 “失败：TypeError: Failed to fetch”，串口打出 `Failed to mount ext2 filesystem...`。
- 原因 1（主因，读源码确认，未上机验证）：ext4 驱动按 `dev_desc->log2blksz` 换算扇区（`fs/ext4/dev.c` `ext4_read_superblock`：`sect = 1024 >> log2blksz`），这个字段只由 `get_device_and_partition()`（即命令行 `ext*load`/`ext*ls`）设置，Octeon MMC 驱动从不设置。网页会话里没先跑过 ext 命令时它是 0：超级块从分区第 1024 扇区读（挂载失败），`ext4fs_devread` 按字节数当扇区数读，1024 字节的缓冲区被写入 1024 个扇区（越界，破坏内存，HTTP 连接随之断掉）。`pa220boot` 走同一条读路径，开机时一样会失败。
- 原因 2：Octeon `mmc_init()` 没有“已初始化”短路，每次调用都完整重新初始化卡片，`mmc_get_dev()` 里还会再调一次。v34 每读一次扇区都要做两次，扫描很慢。
- 修复（`cmd_pa220_web.c`）：
  - `pa220_web_mmc_dev()` 移到存储扫描前，开机后只初始化一次并缓存块设备（和存储快照、备份流一样），每次返回前设 `log2blksz = 9`。存储扫描、分区名、备份源都改用它。
  - `pa220_web_ext_read()` 挂载失败返回 -2；扫描遇到 -2 就把该分区标成 `readable:0`，不再试其他内核路径和 `.bak`，请求照常成功。
  - 系统扫描放进 `call_func_capture()` 运行：驱动打印的挂载失败信息不再刷串口（等级 2 才会打出来）；等级 1 打 `[web] systems scan: N partitions in T ms`。
  - 主机桩 `tests/host/http_lifecycle/include/mmc.h` 加上 `log2blksz` 字段（与真实 `part.h` 一致）。
- 测试：`test_emmc.c` 新增 “挂载失败” 用例（分区报 `readable:0`、只探测一次、请求成功），EMMC 148 → 153 项；8 组全部通过，零警告。

### v34c —— 根据 v34b 实机 T0–T7 的维护（2026-12-05，未构建）
实机结果和证据：`reports/pa220/V34-evidence/RESULTS.md`。
- **零窗口探测（`u-boot/net/tcp.c`、`include/net/tcp.h`）**：T0 下载 8 GB 备份时，在 1432 MiB 处被 `listener guard: RST sent after 4000ms idle` 断开。推断（未验证）是电脑写盘跟不上，把接收窗口降到 0：设备没东西可重传，也不发探测，4 s 后空闲保护就 RST 了；即使窗口更新丢了，也会一直卡住。
  - 现在对端窗口为 0、又没有在途数据时，`tcp_core_poll` 每 `TCP_CORE_PERSIST_MS`（1 s）发一个 keep-alive 式的空 ACK（seq = snd_nxt-1，RFC 1122 4.2.2.17）。对端回的 ACK 带当前窗口：窗口重新打开就继续发；同时这个回包算对端流量，会刷新 web 层的 `pa220_web_progress_ms` 和 TCP 的 `last_activity`。
  - 结果：对端还活着时，空闲保护和 30 s 空闲超时都不会触发；对端真死了，4 s 后照旧 RST。web 层没有改逻辑，只加了注释。
  - 测试：`test_http_lifecycle.c` 新增 `test_33_zero_window_probe`，覆盖探测节奏和格式、不占用重传槽、活着的对端 60 s 不断、窗口打开后停止探测并恢复写入、沉默的对端仍被 30 s 超时断开。P5-2C 由 32 个场景增加到 33 个，共 408 项检查。
- **串口进一步收干净**：
  - 网页保存环境变量的 7 处 `saveenv()` 改走 `pa220_web_saveenv()`：驱动输出（`SF: Detected …`、`Erasing SPI flash...Writing to SPI flash...done`、`Valid environment: N`）用 `call_func_capture` 截下来，只在级别 2 或失败时打出。
  - `pa220_web_uboot_flash()` 和存储快照（`net/pa220_storage_uboot.c`）的 SPI 探测同样处理；后者原来每次填充都重新探测，现在每次开机只探测一次。
  - 注意：`pa220_web_saveenv()` 不能在另一个 `call_func_capture` 里调用，因为捕获不支持嵌套。
- **启动管理页（`bootmgr.js`）**：T4 里 p2 `sysroot0` 有内核但没有内置 root=（多半是原厂内核）。选中这类内核时显示红字提示 `boot.noroot`（中英文都有），仍允许保存。fsdata 已重新生成。
- 文档：测试清单 T1 的核对命令改成正确长度 `0x187608`（原来误写成第一版 v34 的 `0x187528`，导致用户算出 `022d48e1`）；T3、T4 的预期按实测改正。用户上传的证据移到 `reports/pa220/V34-evidence/`，并改成 ASCII 文件名。
- 测试：8 组全部通过，零警告；`pa220_storage_uboot.c` 用主机桩做了 `-fsyntax-only` 检查，零警告。

