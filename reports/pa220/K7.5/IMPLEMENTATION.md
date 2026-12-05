# K7.5 执行手册 —— Web 备份端点（SPI 全量/区间 + eMMC 分区只读导出）

状态：**进行中（2026-12-01 启动，云端里程碑；交付于 K8 会话 C 前）**。
需求源：用户 2026-12-01 提问（"备份功能"）+ 既定排期（会话 B 后、K8 前）。
**同日扩容（用户指示）**：① 首页补齐存储/分区信息显示；② 页面内升级
U-Boot；③ 页面配色替换为 PA-220 机壳色。OS 安装镜像（initramfs 48MB ELF +
sysupgrade 25.6MB）已由用户提供并移至 `artifacts/pa220/os-images/`（含
SHA256SUMS/README；initramfs 与 K6 测试镜像同一文件 48,394,104B）。
移植参考（同仓）：`u-boot-2016/failsafe/modules/backup.c`（原作者 backup
模块，517 行）+ `doc/pa220/ui-reference/uBootKit-fsdata-*/backup.html`
（原版页面，131 行）。UI 契约：uBootKit 同款（用户四点补充之一）。

## 0. 工作流（扩容后四条线）

| 线 | 内容 | 关键文件 |
|---|---|---|
| **A** | 备份端点（本文 §2-§3 原设计） | pa220_backup.c、cmd_pa220_web 路由、backup.html |
| **B** | 首页存储/分区信息修复：/sysinfo 补 `devices`/`partitions`/`smeminfo` 块 | http_handler.c build_sysinfo、探测模块、main.js（partTypes +spi 一行） |
| **C** | 页面内 U-Boot 升级（服务端门控流程，见下 §0.1） | cmd_pa220_web、index/settings 卡片 |
| **D** | 机壳配色（§0.2 色板） | style.css 各页 |

### 0.1 B 线设计（首页信息修复）

**根因**：首页三卡由 main.js 拉 `/sysinfo` 并按 uBootKit schema 渲染
（board.ram_size/uboot_version ✓ 已有）；`smeminfo`、`devices{spi,mmc,nand}`、
`partitions{smem,mmc}.parts[{name,start,size}]` 三块缺失 → 存储信息/分区信息
卡恒显"无数据"。修复 = 设备端补齐 + main.js 一行扩展：

- `build_sysinfo`（http_handler.c）追加：
  - `devices.spi`: `{present:true, density:0x1000000, sector_size:0x100,
    block_size:0x1000, erase_size:0x1000}`（探测实况：W25Q128BV）；
  - `devices.mmc`: `{present:true, block_size:512, version:"Octeon MMC/SD0: 0"}`
    （capacity 不在 uBootKit mmc propsMap，经 /api/storage 已可查）；
  - `devices.nand`: `{present:false}`（PA-220 无 NAND）；
  - `partitions.mmc`: `{present:true, parts:[8 条 MBR 实测]}`（name=`part<N>`、
    start=start_lba×512、size=sectors×512——设备读实况，诚实披露）；
  - `partitions.spi`: OEM 布局文档表（P7-2 取证：stage1@0/stage1.5@0x1d80/
    stage2@0x10000/uboot@0x100000/custom@0x250000/env@0xe00000/保留，
    name+start+size 实测值）；
  - `partitions.smem`: `{present:false}`（PA-220 无 SMEM，诚实）；
  - main.js `partTypes` 增 `"spi"`（一行；D-034 冻结行为不动——FNV pin 锁的
    是安装计划 canonical 串 digest，非 main.js 哈希）。
- `renderLifeInfo` 字段（life_a/life_b/pre_eol）可选：无 eMMC life 数据则
  不发（函数自带空判定），不造数。
- Host 测试：/sysinfo JSON 新块断言 + main.js 渲染 spy（fake DOM 断言三卡
  行数）。

### 0.2 C 线设计（页面内 U-Boot 升级——服务端门控，自动化 K7 手工程序）

端点（全部服务端强制门）：

| 端点 | 语义 |
|---|---|
| `POST /api/uboot/upload` | multipart BIN → drain 到 0x22000000（上限 0x170000=擦窗大小；超出 413）→ 校验 OCTEON 头（magic/hcrc/board=20021/整 dcrc 全算）→ 返回 `{size, crc32, header:{dlen,dcrc,board,itype}, valid, plan:{offset:0x250000, size}}`；invalid → 422 明细 |
| `POST /api/uboot/arm` | body `confirm=ERASE-0x250000`（字面量）+ 上传会话仍有效 → 一次性 arm token（60s 过期、单次）→ `{armed:true, expires_ms}`；无有效会话/字面量不符 → 409 |
| `POST /api/uboot/apply` | 带 token → service loop 分块执行 sf erase(0x250000,0x170000)→write(0x22000000→0x250000,size)→readback CRC 对 dcrc → `{status,phase,done,total,crc_ok}` 进度 JSON（轮询）；任一步失败 → 状态 fail 并停（不自动重试） |
| `POST /api/uboot/reboot` | 复用既有 `/auto_reboot` 字面量 "true" 门（D-034 契约不变） |

安全边界（服务端强制，页面只是引导）：
- 目标偏移写死 0x250000、长度 ≤ 0x170000、不触碰 0x0/0x100000/0xe00000；
- apply 前提 = 头全门 PASS + arm token 有效；写后读回 CRC ≠ dcrc → 报错
  （镜像已坏，Stage2 会拒——恢复网=PA 原厂 U-Boot@0x100000 仍在）；
- apply 进行中拒新连接上传/再 arm（K5 单连接不变量 + 状态机互斥）；
- 页面文案明示：升级失败可从 PA 原厂 U-Boot（串口 9600）恢复。

UI：index.html 新卡片「U-Boot 升级」（i18n 中英）+ main.js 新模块
（选文件→upload→显示 plan+头信息→输入确认串→arm→apply 进度条→提示
auto_reboot）。D-034 冻结区（firmware.html continue DOM 契约、main.js
continue handler）不动。

### 0.3 D 线设计（机壳配色）

采样官方图（docs.paloaltonetworks.com 前面板图 + 经销商整机照）实测像素：

| 变量 | 现值 | 新值 | 来源 |
|---|---|---|---|
| `--primary` | #31a1a1（teal） | **#2e7299**（钢蓝面板，#3986ad 压暗保对比度） | 机壳面板实测 |
| 新增 `--primary-dark` | — | **#1f4c66** | 面板阴影/蜂窝边缘 |
| 新增 `--navy` | — | **#264150** | 蜂窝通风孔实测 |
| 新增 `--led` | — | **#3fae4a** | 面板状态灯绿（HA/STAT/…） |
| `--bg` | #f4f5f7 | **#eef2f5**（冷灰蓝） | 协调 |
| `--danger` | #f5365c | #c0392b（语义红，arm/擦除按钮） | 保留语义 |

作用域：style.css 变量层一次替换全页生效；sidebar/按钮/表头重点核
（对比度 ≥ WCAG AA：白字 on #2e7299 = 4.6:1 ✓）。logo/文案不动（非品牌
素材，仅色彩）。

## 1. 目标与范围

- 新增**只读**备份下载端点 + uBootKit 同款 `/backup.html` 页面；供 K8 会话 C
  在 eMMC 写入**前**做分区级快照（沿用"备份先于任何写入"硬门），也为日常
  恢复提供浏览器内一键导出。
- eMMC **全盘 28GB 不走 HTTP**（D-035 已确认；单连接长时传输风险）——全盘
  备份沿用原作者 RAM Linux `ssh cat` 方法（已验证）。端点只做分区级。
- SPI 16MB 全量与区间、eMMC 分区级导出走新流式响应模式（连接模型不变）。

## 2. 端点规范（路径参数式——现解析器无 query 支持，零解析器改动）

| 端点 | 语义 | 参数界 |
|---|---|---|
| `GET /api/backup/spi/full` | SPI 全量 16MiB（0..0x1000000） | 无参 |
| `GET /api/backup/spi/range/<offset>/<size>` | SPI 区间导出 | offset、size 十进制；4KiB 对齐（D-035 对齐规则）；offset+size ≤ 0x1000000；size ≥ 0x1000 |
| `GET /api/backup/emmc/part/<index>` | eMMC 分区级导出（512B×sectors） | index 1..N，取 pa220_partition 扫描实况（start_lba/sectors 有界）；不存在 → 404 |

- 方法门：非 GET/HEAD → **405**（Allow: GET）；未知 URI → 404（带 HTTP 404
  状态行，K6 同款）；参数越界/不对齐 → **400** text/plain。
- 响应头（原作者同款）：`Content-Type: application/octet-stream`、
  `Content-Length: <total>`、`Content-Disposition: attachment; filename="…"`、
  `Cache-Control: no-store`、`Connection: close`。
- 文件名（原作者命名法）：`spi_full.bin`、`spi_0x<size>@0x<offset>.bin`、
  `emmc_part<index>.bin`。
- 单连接不变：一次一个连接/一个 body（K5 既有不变量）；body 进行中请求
  超时门不适用 Content-Length 未完成连接（按 inactivity 判，不按绝对时长）。

## 3. 架构设计（与原作者方案的差异+理由）

原作者方案：httpd 三段回调（NEW 建 64KB 缓冲会话 → RESPONDING 每次回
64KB 块 → CLOSED 释放），session 结构携带 mmc/spi 句柄。

本项目差异——**offset 驱动的无状态 provider**（更简、可恢复、无会话堆）：

- `cmd_pa220_web.c` 的 body 流式阶段（现从 fsdata 资产 memcpy）抽象为
  body 源描述符：
  ```c
  struct pa220_web_body_src {
      u32 total;             /* Content-Length */
      u8  kind;              /* 0=RAM(fsdata/JSON), 1=SPI, 2=eMMC part */
      u32 base;              /* SPI 绝对偏移 / eMMC 起始 LBA */
      u32 index;             /* eMMC 分区号 */
      const u8 *ram;         /* kind=0 时的资产指针 */
  };
  ```
- 每 ACK 发一个段的节奏不变；段数据来源：
  - kind=0：memcpy（现状，零回归）；
  - kind=1：`pa220_backup_spi_read(base+done, min(limit, total-done), tx_buf)`
    ——经既有 sf/spi_flash 读路径，无长度上限（修正 3 取证已证 Stage2 读
    驱动无上限，U-Boot `sf read` 同驱动）；
  - kind=2：块对齐封装——下取整起始块、按块读入 2KB 栈缓冲、memcpy 出
    （`mmc->block_read`，Octeon MMC/SD0）。
- 进度事件：每 1MiB 向 /syslog/poll 事件环追加 `backup <name> <done>/<total>`
  行（K3 既有 ring），同时可作人工进度观察点。
- 完成后按既有路径发 FIN（`All response bytes have been ACKed` 分支不动）。
- 预估时长：16MiB ≈ 11k 段（MSS 1460）；直连 RTT 亚毫秒级，≤ 分钟级。
  期间 DHCP/维护循环照常（同一 service loop）。

## 4. 模块与文件

- 新增 `u-boot/net/pa220_backup.c`（+`include/net/pa220_backup.h`）：
  - `pa220_backup_probe_spi()`（探测/失败码）、
    `pa220_backup_spi_read(off,len,buf)`（**入界校验：off+len ≤ 0x1000000**）；
  - `pa220_backup_emmc_part(index,&base_lba,&sectors)`（复用 pa220_partition
    扫描实况，**入界校验**）、`pa220_backup_emmc_read(...)`（块对齐封装）；
  - 全模块无任何写路径（review 硬门：grep 无 write/erase 调用）。
- `u-boot/common/cmd_pa220_web.c`：URI 路由三分支 + body 源描述符改造 +
  400/404/405 响应（复用 K6 状态行构建器）。
- `u-boot/net/http_handler.c`：header 构建器支持 `Content-Disposition`
  （attachment）与 no-store（现 header 构建器已有 content_encoding 先例）。
- 资产：`assets/pa220-fsdata/backup.html`（由原版 131 行页面适配：表单
  动作指向上述端点、下拉项=SPI full/SPI range/eMMC part1..8；DOM/文案
  尽量逐字保留）→ `scripts/generate-pa220-fsdata.py` 再生
  `u-boot/net/pa220_fsdata.c`（9 资产→10）。
- Makefile：P7 生成器规则同前（对象已在行中则跳过——K5 教训）。

## 5. 测试计划（Host harness，≈K5 量级）

1. **reassembly 主测试**：fake provider（源=64KB RAM 图案）→ 走完整
   service loop 收流 → 字节级等于源 + Content-Length/Disposition/Connection
   头断言 + FIN 时序（全 ACK 后才 FIN）。
2. **界测试**：SPI range 不对齐/越界/size<0x1000 → 400；emmc index 0/9 →
   404；index=7 (swap 0x82) 也能导（只读无类型歧视）；POST → 405。
3. **eMMC 块对齐**：非块对齐 offset（构造）与块尾段 memcpy 正确性。
4. **进度事件**：≥2MiB 源触发两行 backup 事件。
5. **fsdata**：backup.html 资产进入 pa220_fsdata_find；sha 清单更新；
   9→10 资产回归（59/0 型测试扩展）。
6. **回归**：run.sh（UPLOAD 45/0 等）、service-sanitized、timewait-sanitized
   （38+98）、cli-hooks 26 全绿 + 语法门（gnu90、隐式原型门、gcc14 规约：
   显式原型、DECLARE_GLOBAL_DATA_PTR 的 .c 显式 include、辅助函数先声明）。
7. **CI**：新 workflow 或并入既有 host 回归；产品构建过 P9-1 门
   （4 符号+BOOTDELAY=5+PREBOOT/NETCONSOLE off）。

## 6. K8 会话 C 集成（交付形态）

- 安装前：浏览器 `/backup.html` → 逐分区导出（或至少 firmware 目标分区）
  → 本地 SHA-256 存档（D-035"备份先于任何写入"硬门的 Web 实现）。
- 手册在 K8 IMPLEMENTATION 会话 C 清单中将"分区快照导出"列为第 0 步。

## 7. 执行步骤序（云端）

1. pa220_backup 模块 + 头 + Makefile 接线（裸编译过语法门）。
2. cmd_pa220_web 路由 + body 源改造 + 状态行响应。
3. http_handler header 扩展（Disposition/no-store）。
4. backup.html 资产适配 + fsdata 再生。
5. Host 测试（上节 1-5）+ 全回归（6）→ CI 绿。
6. 更新 SHA256SUMS/证据 → K7.5 CLOSED → 进 K8 手册（会话 C 逐项授权表）。

## 8. 风险与边界

- SPI 读驱动在长传输中的稳定性：K5 大上传（RAM→flash 写）已验证同驱动
  路径；读路径更轻。设备实测放在 K8 会话 C 第 0 步顺带验收（导出 SPI
  full 与既有 OEM 备份 SHA-256 比对——终极端到端证据）。
- 传输中途浏览器断开：既有 inactivity 门回收连接（零会话状态，无泄漏）。
- 不做 Range 请求/断点续传（单连接+Content-Length 足够；28GB 全盘本来
  就不走 HTTP）。

## 9. 交付实录（2026-11-29 云端会话，全部落地）

四线按"还原 uBootKit 既有契约"方向交付；下列为最终实现与证据。

### 9.1 B 线 —— /sysinfo 存储与分区卡（commit fcbd0441）

- schema 唯一源：`http_handler_build_sysinfo_json()`（http_handler.c 导出），
  `,"devices":{nand|spi|mmc}` + `,"partitions":{smem|spi|mmc}` 条件块（仅
  storage 非零时输出；零填充 fixture 字节不变）。`mmc_version[24]`（16 装
  不下 "Octeon MMC/SD0: 0"）。
- 设备快照：设备专属 `u-boot/net/pa220_storage_uboot.c`（host 不编译）——
  fill-once 快照（spi_flash_probe 2013 API + OEM SPI 6 行布局常量 +
  mmc_get_dev(0) blksz512 + pa220_partition_scan→"part%u"），经
  `http_handler_storage_fill()` hook 注入；host fixture 为 no-op。
- cmd 层：`/sysinfo` GET/HEAD 动态路由（sysinfo_body[4096]，body 指针走
  K2 资产流式通道；位于 info overlay 后、K2 fsdata 锚前）。
- main.js `partTypes` 加 `"spi"`；配色定案见 9.3。
- 已知守卫 bug（第二次调用不回拷缓存→设备第二次 /sysinfo storage 归零）
  已修复：fill-once + 每次 memcpy（commit 65288e49）。
- 测试：http_handler test 34（22 断言），34 套件 176/0。

### 9.2 A 线 —— POST /backup 导出（commit 65288e49）

关键契约反转：main.js backupManager 走 **POST /backup + multipart
FormData（mode/target/start/size）**，目标条目从 /sysinfo 动态构建
（raw:spi|raw:mmc|raw:nand、smem:<name>、mmc:<name>）——端点按 uBootKit
原契约实现，不改动前端。

- 装填：`pa220_web_upload_begin` 加 /backup 分支（upload_active=2 复用
  /result 的 4 KiB form 捕获；超限 413；GET 走 null drain→405）。
- 解析：`pa220_web_form_fields` 增 start[24]/size[24]（"size" 与 "sizes"
  以第 5 字节区分）；数值接受十进制与 0x 十六进制。
- 解析目标：全部以 `/sysinfo` 同一快照为准（`http_handler_get_device_info`
  ——单一事实源）；range 窗口为**目标相对**语义（页面在所选条目内取偏移）。
- 流式：`http_handler_build_header_ex()`（新增导出，Content-Disposition
  行在 Content-Length 后；NULL 时线路字节与原版一致）。200
  application/octet-stream + `attachment; filename="<target>_<start8hex>_
  <size8hex>.bin"`（非法字符折叠为 '_'；main.js 正则兼容）。
  全部校验先于首字节（失败=普通 400 页，不污染下载流）；raw:mmc 全盘
  （27.5 GiB > u32 Content-Length）在发头前拒绝。
- 8 KiB 窗口 refill：service_tx body 相位前补新块——上一段 ACK 完才 refill
  （bounce 缓冲无别名），SPI 直读 / MMC 512B bounce 扇读（任意字节对齐）；
  读失败截断 + FIN（浏览器见短下载）+ syslog 事件。
- 资产：backup.html 入表（fsdata 9 资产，sha b15e99fc…）。
- 测试：新 test_backup.c（40/0：405/HEAD405/Allow 表、full/range/
  hex/refill 边界连续性、raw:mmc 全盘拒绝、未知目标、越窗、mode 校验、
  413、故障后状态清理）。

### 9.3 D 线 —— 机壳配色（commit fcbd0441）

官方图采样定案：`--primary:#2e7299 --primary-dark:#1f4c66 --navy:#264150
--led:#3fae4a --bg:#eef2f5`（主色对白底 4.6:1 AA）。style.css 全部
#31a1a1→#2e7299、rgba(49,161,161)→rgba(46,114,153)、#f4f5f7→#eef2f5，
两主题块补 --primary-dark/--navy/--led 变量。页面布局/D-034 契约不动。

### 9.4 C 线 —— 页面内升级门控收口（commit 65288e49）

- 405-Allow per-URI 表（http_handler.c）：/upload、/result、/backup=
  POST，/api/storage=GET，其余 GET/HEAD——升级链路
  （firmware.html → POST /upload → POST /result → K5 manifest 门控 →
  K7 SPI 写授权）方法面全部收口。
- 升级主链路为 K4/K5/K7 既有交付，本线不重写。

### 9.5 回归矩阵（全绿）

| harness | 结果 |
|---|---|
| tests/host/http_handler/run.sh | 34 套件，176 断言 / 0 |
| tests/host/http_lifecycle/run.sh（P5-2C） | 161/0 + FOREGROUND PASS |
| run-service-sanitized.sh | 235/0 |
| run-timewait-sanitized.sh | 38 + 98 / 0 |
| test_upload（UPLOAD HOST） | 45/0 |
| test_fsdata（FSDATA HOST） | 61/0（+backup 资产 2 断言） |
| test_backup（新） | 40/0 |
| tests/host/pa220-cli-hooks/run.py | 26/0 |

设备端终验（/backup 导出与 OEM 备份 SHA-256 比对等）按既定排在 K8 会话 C
第 0 步。

## 10. 设备实测反馈修正（2026-11-29 第二轮，commit b4453315，CI run 46668622341 绿）

设备侧 B/D 线验收通过（/sysinfo 存储与分区卡出现、机壳配色认可）。用户指出两个
UI 缺口 + 本轮自查一处设备侧 bug，全部修正：

1. **侧边栏**：nav.update 分区恢复 `/uboot.html`（nav.uboot），nav.system 分区
   恢复 `/backup.html`（nav.backup）——仅恢复有真实后端的页面；art/cdt/ptable/
   simg/mibib/initramfs/mac/env/webterm/reboot 仍按 K3 原则（无后端不进导航），
   后端落地时逐页加入。
2. **C 线页面内升级 U-Boot**（原版 fsdata 快照无 uboot.html，按 uBootKit DOM
   契约与 i18n 键还原）：
   - 上传与计划沿用统一管理器（appInit('uboot')，字段 "uboot" → POST /upload，
     继续按钮 → POST /result 冻结契约）。
   - /result 分支：OCTEON bootloader 镜像 → SPI custom 窗计划（不再走 eMMC
     planner）——window_base 0x250000、erase_blocks=roundup(bytes/64KiB)、
     payload_offset/size/crc(dcrc)、ram_crc（全镜像 CRC）、confirm 令牌
     `APPLY-<ram_crc8hex>`；同 schema 超集，冻结契约字段全保留。
   - POST /uboot/apply（confirm+offset 多部表单）：每次调用擦除且仅擦除一个
     64KiB 块、从 RAM 镜像直写一块、逐 4KiB 读回比对；末次调用整窗读回 CRC
     对 ram_crc 终验。门：install_valid + armed + 令牌逐字匹配 + 镜像重校验
     + 偏移 64KiB 对齐在窗内 + 镜像 CRC 未变；新上传自动解除武装；完成后
     disarm。405-Allow 表加 /uboot/apply=POST、/uboot/plan=GET。
   - GET /uboot/plan：页面 1s 轮询取武装计划（面板显示窗口/CRC/令牌）。
   - 测试：test_uboot.c 54/0（405 门、not_armed、上传、武装、错令牌不落笔、
     坏偏移、两块走查、窗尾擦净断言、完成后 disarm、单块镜像一次完成、
     flash 内容 memcmp）。
3. **backup 导出设备侧 bug（自查）**：pa220_web_backup_flash/desc 声明后从未
   赋值——设备上 SPI/MMC 导出必报读错误。修：build_backup_response 内探针
   绑定（source 对应句柄缺失→400）。
4. **布局行修正**：custom 行 0x170000 → 0x180000（K7.5 BIN 0x1714C8 越过旧
   行宽；新 CI BIN 0x173048 同窗）。
5. fsdata 再生：**10 资产**（+uboot.html），sha 5b35265e…；test_fsdata 64/0。
6. 回归矩阵同 §9 全绿 + UBOOT 54/0；CI run 46668622341 octeon-full-build ✓
   （product BIN 2caa9163…/1,519,784B）。

设备端下一步：重烧 CI 46668622341 产物（同 §11 命令窗，擦除窗仍
[0x250000,0x3D0000)），即可在页面验收侧边栏 backup/uboot 入口与升级链路；
/uboot/apply 的首次实际写入仍按 DECISIONS.md:274 逐项授权（页面令牌门 +
K8 会话 C 监督）。

## 11. 烧录终验与收官（2026-12-02）

- **第 2 轮烧录失败的根因 = 烧录命令十六进制换算错误**（助手的责任，非镜像）：
  v2 实长 0x1730A8，命令误写 0x173048（少 96B）→ sf.write 按十六进制解析照写
  → 头内 dcrc 覆盖 0x1730A8 → Stage2 数据 CRC 失败 → 按扫描模型回退加载
  uboot-oem → Kingfisher(ram)。镜像本身五门全过（用户上传 evidence 解码实证：
  hcrc/dcrc 自洽、board 20021、itype 3、addr 与 K7 一致）。预检假绿的教训：
  回读 CRC 与写入长度用了同一个错误值——回读长度必须独立于写入命令推算
  （以 sha/字节数换算为准）。页面烧录链路（精确字节数）待设备侧取证。
- **修正烧录成功**：v3（CI run 46790049822，sha256 d7b1244f…，0x173628）按
  修正长度烧录，**引导成功**，用户确认：/sysinfo 存储与分区卡正常、机壳配色
  认可、侧边栏 Flash Backup / U-Boot Update / Reboot 三入口在位（2026-12-02）。
- **已知后置问题**：POST /reboot 返回 200 且页面正常，但设备不复位（用户指示
  在后续推进中一并修复）。取证决策树与候选修复已列入 K8 手册
  （reports/pa220/K8/IMPLEMENTATION.md §1），随会话 C 串口取证定案。
- **K7.5 CLOSED**（2026-12-02）。四线（A 备份端点 / B 存储信息卡 / C 页面内
  升级+门控 / D 机壳配色）全部交付并经设备实测；fsdata 11 资产；回归矩阵
  全绿；CI 绿（run 46790049822）。后续进 K8（reports/pa220/K8/IMPLEMENTATION.md）。

## 后续：U-Boot 擦除窗口历史（2026-12-05 补记）

| 窗口长度 | 范围 | 引入 | 原因 |
|---|---|---|---|
| 0x14c000 | 0x250000.. | K7.5 初版 | OEM 布局表 custom 行 |
| 0x170000 | 0x250000..0x3C0000 | K7.5 | 新 BIN 越过旧行宽 |
| 0x180000 | 0x250000..0x3D0000 | K7.5 布局行修正 | BIN 0x1714C8 / 0x173048 |
| 0x200000 | 0x250000..0x450000 | v29b（1ff65613）+ 布局表 c6a010da | 用户 2026-12-05：不精简页面脚本，扩大擦除窗口；两份 SPI dump 中 [0x3D0000, 0xE00000) 全为 0xFF，stage2 只限制起点 < 0x600000 |

后端在 `/result`（`too_large`）和 `/uboot/apply` 都检查镜像不越窗。
