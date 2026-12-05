# PA-220 U-Boot Web 升级（K8）交接文档

- 日期：2026-12-03 起草（v26 发布日）；2026-12-04 同步至 v28c（会话 8dd2788f）。当前状态见 reports/pa220/K8/ 下最新的 RESUME 接续文档
- 主线：`arena/c9552be4-uboot-qsdk12-5-build`（基线 `feature/pa220-ubootkit-web` @ 473a1a9c）。各会话只推送自己的 `arena/<id>` 分支，由用户快进同步到主线（见根目录 AGENTS.md）
- 本文档读者：接手 PA-220 U-Boot Web 升级（uBootKit 一键装机）的工程师/代理
- 真源参考：uBootKit 上游 `chenxin527/uboot-qsdk12.5-build`（fsdata/env 模型与冻结前端 main.js 的语义基准）
- 详细逐版本日志：`reports/pa220/K8/IMPLEMENTATION.md`（本文是其浓缩+导航）

---

## 0. 一页状态

当前状态见 reports/pa220/K8/ 下最新的 RESUME 接续文档

**v34 时点速览（2026-12-05）**：
- 设备运行 v33；出厂分区表未动；p3 是 OpenWrt ext4 根文件系统（`scripts/pa220-install-p3` 安装，内核 `p3:/boot/vmlinux.oct3-mp`），用户确认能启动。
- v34 代码完成、未构建：启动管理页（`/boot.html` + `bootmgr.js`，`/api/systems`、`/boot/plan`、`/boot/apply`）、`pa220boot mmc 0:N`（在 RAM 里修正内核 `root=`，串口前缀 `[boot]`）、默认 bootcmd 回退 p3（补丁 0019）、安装页文件系统保护（`overwrite_fs`）、擦除不再越界到 p2（B1）、串口分级 `pa220_web_log` 0/1/2。功能说明见 `doc/PA220.md`“当前状态”，收尾清单见 `reports/pa220/WRAPUP-CHECKLIST.md`，接续见 `K8/RESUME-NEXT-SESSION.md` §1。

**v28c 时点速览（2026-12-04，历史）**：
- 设备现状（用户报告）：**没有重新分区**（仍是出厂 8 分区表）。OpenWrt initramfs-kernel 已通过 web 写入 part3，开机由 bootcmd 从 part3 读进内存引导：
  `mmc read 0x21000000 0x7A21c0 0x17138 && bootoctlinux 0x21000000 numcores=4 endbootargs mem=0`
  （0x7A21C0 = 8004032 = part3 起点；0x17138 = 94520 扇区 = 48,394,104 B）
- 网页刷写流程（v28c）：firmware / uboot / initramfs 页是 uBootKit 原版空壳，`apply.js` 在原版卡片内完成 plan → 令牌 → apply → 回读，用圆形进度。**写入只由用户点击触发**（v24–v27 的“轮询到 armed 就自动开写”和卡片外的面板都已删除）。
- P3（重分区与目标分区）：**代码完成（P3-1~P3-5），未构建、未上设备**，等用户同意后构建。设计、实现和设备测试清单见 `reports/pa220/K9/REPARTITION-DESIGN.md`。之后是 R 阶段（整盘写回 + 读写速度优化，同文 §8）。
- 本文 §4–§6 是 v24–v26 的历史分析，涉及 firmware.html 内联脚本、ensureApplyPanel、browser-sim 的内容都已过时，仅作背景。

**一句话背景**：PA-220 的 OEM U-Boot 需要换成带 web 升级服务的自研 U-Boot。
固件本体（SPI custom 区）烧录链路早已打通且稳定；卡了数月的是"网页上传后
点击更新，设备永远不开始写 eMMC"。v24 找到并修掉根因（§4）。

---

## 1. 设备与环境

- 硬件：Palo Alto PA-220，CN7130-AAP pass1.2（Octeon III，4 核 1GHz / IO 500MHz / DDR 800MHz），8 GiB DRAM
- SPI：W25Q128BV 16 MiB；自研 U-Boot 位于 custom 区 `0x250000+0x200000`（v29b 起，原 `+0x180000`；`[0x3D0000,0xE00000)` 在 dump 中全为 0xFF；stage2 只限制起点 < 0x600000）
- eMMC 分区（LBA/512B 扇区，权威值；来源：main 分支根目录 `emmc-sfdisk.txt` / `emmc-parted.txt` / `pa220-mmcblk0.img.txt`，以及 2026-12-04 设备 MBR 读回）：

| 分区 | 起 LBA | 扇区数 | 类型 | 出厂文件系统 / 用途 |
|---|---|---|---|---|
| p1 | 16 | 3,952 | 主 0x83 | ext2，1.9 MiB（OEM） |
| p2 | 3,968 | 8,000,064 | 主 0x83 | ext3，PAN-OS sysroot0。**保持不动=回滚通道**，v28c 起 `/result` 拒绝任何与它重叠的目标（P3 起：只要实时表里还有起点 3968 的分区；R3 整盘重分后解除） |
| p3 | **8,004,032 (=0x7A21C0)** | 8,000,064 | 主 0x83 | 出厂 ext3 sysroot1；2026-12-05 起是 **OpenWrt ext4 根文件系统**（`pa220-install-p3`，无 `64bit`，内核 `/boot/vmlinux.oct3-mp`）。web 安装默认目标仍是 p3，v34 起有文件系统时需额外勾选 |
| p4 | 16,004,096 | 41,798,656 | 扩展 0x05 | 到磁盘末尾 |
| p5 | 16,004,112 | 24,000,048 | 逻辑 0x83 | ext3，11.4 GiB |
| p6 | 40,004,176 | 8,000,048 | 逻辑 0x83 | ext3，3.8 GiB |
| p7 | 48,004,240 | 3,952 | 逻辑 0x82 | swap |
| p8 | 48,008,208 | 9,794,544 | 逻辑 0x83 | ext3，4.7 GiB |

  容量 57,802,752 扇区（29,595,009,024 B）。逻辑分区数据 = EBR + 16 扇区。设备 MBR 读回（`mmc read 0x20000000 0 1; md.b 0x200001be 0x40`）：
  ```
  200001be: 00 01 01 00 83 03 10 3d 10 00 00 00 70 0f 00 00
  200001ce: 00 00 01 3e 83 03 d0 ff 80 0f 00 00 40 12 7a 00
  200001de: 00 03 d0 ff 83 03 d0 ff c0 21 7a 00 40 12 7a 00
  200001ee: 00 03 d0 ff 05 03 d0 ff 00 34 f4 00 00 cc 7d 02
  ```
  （2026-12-04 之前的文档把 p3 写成 0x7A2420、把 p5 写成到磁盘末尾，都是错的。）
- 网络：设备 `192.168.1.1`，HTTP 服务端口 80；串口进 U-Boot 控制台（autoboot 5 秒窗口，或 `pa220 ubootenter` 的 UBOOT:ABORT 机制）
- 关键内存地址：`loadaddr=0x21000000`；上传暂存 `0x20000000`；设备读回验证暂存 `0x23000000`
- 目标固件：OpenWrt `openwrt-octeon-generic-pan_pa-220-initramfs-kernel.bin`，48,394,104 字节，RAM CRC **5b58e78e**
- 面包屑：initramfs 48,394,104 B = 94,520 扇区；apply 块大小 128 KiB（256 扇区）→ 共 **370 块**（369 满块 + 尾块 28,536 B）

---

## 2. 关键文件地图

| 路径 | 内容 |
|---|---|
| `u-boot/common/cmd_pa220_web.c` | web 服务与安装执行器：上传 /result（武装）/mmc/plan（查询）/mmc/apply（逐块写+回读校验）、auto_reboot、U-Boot 区升级同理。**v24 修了 /mmc/plan armed JSON 少一个根闭括号**（~行 1111） |
| `u-boot/net/http_handler.c` | HTTP 层。v23 起全响应注入 `Cache-Control: no-store`；**第 719 行 `Connection: close` 硬编码=事实连接模型（每请求一连接），勿按 keep-alive 建模** |
| `u-boot/net/http_handler.h` | `HTTP_HANDLER_HEADER_CAPACITY`=256（v23 由 192 扩容；**给响应加头必须复核容量**） |
| `assets/pa220-fsdata/firmware.html`、`uboot.html`、`initramfs.html` | v28c 起是 uBootKit 原版空壳（只有 head + `<body onload='appInit("…")'>`），与上游 `upload_html_handler` 生成的页面一致 |
| `assets/pa220-fsdata/apply.js` | v28c：包装 FileUploadComponent 的 `continue` / `showSuccess`；`/result` 返回已武装的 install 后，在原版卡片内跑 plan → 令牌 → apply（firmware：`/mmc/*`；uboot：`/uboot/*`），圆形进度，完成态用原版文案。P3：firmware 页在 `#uploadSuccess` 内插入“安装选项”（目标分区、bootcmd、重新分区 → `/repart/plan`、`/repart/apply`），并给 `/result` 追加 `target`、`set_bootcmd` |
| `assets/pa220-fsdata/main.js` | **冻结前端（UBootKit 原版）**，勿改（v28c 起 i18n 与 `continue()` 和上游逐字一致；剩余差异：侧边栏、reboot 用 POST、上传 status 0 重试一次、备份 partTypes 加 spi）。要点：`appInit('firmware')` → `FileUploadComponent.render()` → **`document.body.innerHTML` 整体重建**；`t()` 是全局函数可用；POST /upload(1973)、POST /result(2041) 由它发出 |
| `u-boot/net/pa220_fsdata.c` | 由 `scripts/generate-pa220-fsdata.py` 从 assets 生成（gzip 存储）。**改 assets 后必须重新生成**，并记录输出 sha256 |
| `tests/host/http_lifecycle/` | host 全套件：`bash run.sh`（EMMC/UBOOT/BACKUP/FSDATA/WEBENV/FOREGROUND/UPLOAD/TIME_WAIT…）；`run-service-sanitized.sh`、`run-timewait-sanitized.sh` 双 sanitized |
| `tests/host/web-emu/` | v28c：真实后端 + 真实 socket 的模拟器（假 eMMC/SPI/env/MAC；P3 起 eMMC 上是真实出厂 MBR + EBR，由真实 `pa220_partition_scan` 解析，重分区后各页面看到的都是新表），加 `audit/` 下的无头 Chromium 审查脚本（截图、完整刷写流程、逐个点按钮、和上游原版并排对比）。用法见目录 README。取代已删除的 `tests/host/browser-sim/`（v24 的 jsdom 回放） |
| `assets/pa220-fsdata/boot.html`、`bootmgr.js` | v34 启动管理页（侧边栏入口在 Initramfs 之后）。脚本不能叫 `boot.js`：fsdata 符号去掉扩展名，会和 boot.html 撞名 |
| `assets/brand/panw/` | 官方 logo 原件（约 47 MB，CMYK / RGB），不进 fsdata |
| `scripts/pa220-install-p3`、`reports/pa220/K10/` | 在 initramfs 里把 OpenWrt 只装到 p3（不动分区表），内核改一个字节让 root 指向 p3 |
| `patches/pa220/0019-pa220-default-bootcmd-p3.patch` | v34：默认 bootcmd 追加 `; pa220boot mmc 0:3` |
| `reports/pa220/WRAPUP-CHECKLIST.md` | 收尾清单（A–G） |
| `reports/pa220/K8/IMPLEMENTATION.md` | v8→v34 逐版本实现与证据日志 |
| `reports/pa220/K8/evidence/` | 用户交付的取证：`192.168.1.1.har`(v19)、`_v20/_v21/_v22/_v23.har`、串口文本、`raw_spi_*.bin` SPI 全量 dump |
| `artifacts/pa220/builds/latest/` | CI publish 推送的**可烧 BIN**（每版带 .sha256） |

---

## 3. 版本谱系（v19→v28）

| 版本 | commit | CI run | BIN（sha16 / 字节 / crc32） | 结论 |
|---|---|---|---|---|
| v20 | 8b0b4b89 / publish 8b0b4b89… | 47023639638 | 796da8ef… / 1,535,624 (0x176E88) / 28926171 | 服务生命周期 v20；设备复测仍 0 apply |
| v21 | 98507b09 / publish 1bc0f424 | 47037051000 | 4bef2b43… / 1,535,976 (0x176FE8) / 61C04076 | req/upload_active 8 处清零+接管不变式；仍 0 apply |
| v22 | c03c8f19 / publish 4ff381cf | 47056085395 | fc53cde1… / 1,536,328 (0x177148) / F52AE54A | 一键流页面（armed 即自动开写）；**仍 0 apply** |
| v23 | 836e71a8 / publish 79465bdc | 47060800731 | dd751f96… / 1,536,392 (0x177188) / 1aa28aa2 | no-store 头（缓存理论——后被无痕模式证伪）；仍 0 apply |
| **v24** | **d8d8e524** / publish b974f290 | **47077269742** | **e62fd5467beaf4ae / 1,536,840 (0x177348) / aef7bb9d** | **根因修复**（§4）；全套件绿+模拟端到端走通；设备复测：一键流首次走通，暴露四缺陷（§4b） |
| **v25** | **69f2d1d5** + 文档 16240d5d / publish **40882218** | **47095841912** | **38d923cb8f4e9b35 / 1,540,488 (0x178188) / 623970ec** | 四缺陷修复（§4b）：假完成提示、写速度 bulk erase、guard 刷窗+done 幂等 replay、network 端点 |
| **v26** | **3d557c7d** + 文档 7765cec5 / publish **bbc5607a** | **47136089174** | **aa960d72dc34a57a / 1,541,256 (0x178488) / 4f8abc1d** | 两缺陷再修（§4c）：写路径 512KiB 对齐 staging+擦除组 collateral+计时插桩；uboot 页 armed 自动开写 |
| **v26b** | **4100fd2b** / publish **5089d0a1** | **47246377594** | **48af5f653874fb41… / 1,542,184 (0x178828) / 50ecafa** | v26 设备复测（§4d）：缺陷①确认修复；缺陷②根因=main.js 重渲染销毁 #ubootApply 面板→v26b ensureApplyPanel+token 前置+空 token 守卫+页面版本标记；jsdom 仿真验证 |
| **v27** | **cc366bf2**（文档 bdae0f19） | 未单独构建 | 未单独构建 | 圆形进度；uboot 页去掉自定义升级功能；设备验证：未验证 |
| — | c82e78fc | 47282328535 失败（cli-hooks） | — | 网页终端 + MAC 管理；设备验证：— |
| — | c82f981e / publish **45c07fbd** | **47287839435** 成功 | **ef321026dafeb1fb… / 1,548,392 / aa504280** | 测试桩 cmd_tbl_s 的 usage 字段挪到 cmd 之后；设备验证：未验证 |
| v28 | 1bf96c92 | 未构建 | — | initramfs / ptable / cdt；设备验证：不可烧录，已被 v28b 取代 |
| v28b | 2cb86388 | 未构建 | — | 删除 cdt；ptable/cdt 上传类型一律拒绝；设备验证：未验证 |
| **v29（P3）** | 74878502 + ce55ba11 / publish **6c5c92ef** | **47459398249** 成功 | **df548e471203b661… / 1,561,576** | P3：firmware 页安装选项（目标分区、bootcmd、重新分区 `/repart/*`）；擦除终点按 group 向下对齐；详见 K9；设备验证：未验证 |
| **v28c** | dc1a1705 + 714082f2 / publish **23e53002** | **47356050909** 成功 | **55178e5301618d94… / 1,545,672 / 01b7df6c** | 刷写显示按 uBootKit 原版重做（apply.js，进度在卡片内）；U-Boot 更新并重启生效；initramfs 接受 MIPS ELF，命令顺序修正；env 只列已设置变量；webterm cmdlist 不再截断；/index.html；part2 目标保护；删除 v24 repartition 分支和 ptable/cdt 死代码；/api/storage JSON；详见 K8/IMPLEMENTATION.md v28c；设备验证：未验证 |

v8–v18 的服务生命周期教训（静默丢弃→RST→年龄门→相位锁→状态不变式→显式提示）已收敛进 v20/v21，与本根因无关，细节见 IMPLEMENTATION.md。

---

## 4. 根因分析（v24 核心，接手必读）

用户长期观察：上传 200、/result 200、plan 轮询健康（每秒 1 次、200、48-146ms），
**但 0 条 POST /mmc/apply，无面板、无报错**。v19-v23 每版都在"服务生命周期/缓存"
方向修——全部无效。v23 复测（无痕模式）后对 HAR 逐字节取证，定位**两层独立缺陷**：

### 缺陷 A：`/mmc/plan` armed 响应不是合法 JSON（服务器，一字 bug）

- armed 后的 plan body **少了根对象最后一个 `}`**：格式串以 `…"confirm":"…"}}` 结尾
  （闭 install、info），根对象从未闭合；正确应为 `}}}`（对照 /uboot/plan 构造）。
- 险恶性：**body 368B 与其 Content-Length 完全自洽**，HTTP 层、TCP 层、HAR 全部"正常"。
- 后果：页面 `r.json()` 对每条 armed 响应抛 SyntaxError，被 pollPlan 的
  `.catch(function(){})` **静默吞掉** → armed 分支永不执行 → 0 apply。
- 证据：v23 HAR 20/20 条 armed body `json.loads` 失败（`Expecting ',' delimiter:
  line 1 column 369 (char 368)`，恰好在 EOF）；not_armed 的 84B fail JSON 括号平衡
  全部合法（所以"未武装"阶段一切正常，极具迷惑性）；**v22 HAR 34/34 条同样损坏**
  （v22 当时误判为"缓存旧页面"，实际同一缺陷）。
- v24 修复：`cmd_pa220_web.c` MMC plan 格式串 `}}` → `}}}`。

### 缺陷 B：静态面板在页面初始化时被整体销毁（页面，DOM 生命周期）

- 冻结前端 main.js 的 `FileUploadComponent.initForPage()` 取 `container =
  document.body` 且 `render()` 执行 **`body.innerHTML = 模板`** —— 在
  `appInit('firmware')`（body onload）那一刻，静态 firmware.html 里手写的
  `#mmcApply` 面板、`#mmcConfirm`、`#mmcApplyBtn`、进度条、状态行**连同按钮
  click 绑定全部销毁**，替换为 main.js 自己生成的模板（无这些节点）。
- 后果（即使缺陷 A 修复后仍会卡）：旧 `showPanel()` 首行 `$("mmcApply")` 为
  null → `if (!panel) return;` 静默返回（armed 不置位、token 不设置）；手动按钮
  也从未绑定过（load 时节点已死）。
- 证据：jsdom 探针——页面加载完成后 `document.getElementById('mmcApply') ===
  null`，而 main.js 模板标记 `#upload-container` 存在；HAR `_initiator` 证明
  轮询确实来自页面内联脚本（firmware.html:155 ← :271）、/result 来自
  main.js:2041（页面代码在跑，排除"没加载"类猜想）。
- v24 修复：firmware.html 新增 `ensureApplyPanel()`——showPanel 首行调用，面板
  缺失即在**重建后的活 DOM**（`.main`）中动态重建整棵面板子树并绑定按钮；
  一键语义不变（面板纯进度显示，armed 即自动 applyChunks，无二次点击）。

### 浏览器级 A/B 复现（tests/host/browser-sim/，决定性证据）

jsdom + undici 真实 fetch 跑**设备原版** main.js+firmware.html，mock 按 HAR 契约回放：

| 场景 | 结果 |
|---|---|
| 损坏 JSON（=v22/v23 设备现状）+ 打补丁页面 | **0 条 apply、无面板、无报错、轮询每秒永续** —— 与设备 HAR 逐行为一致 |
| 合法 JSON + 打补丁页面 | armed 首轮询即 showPanel（`display:block`，"Plan armed — window [eMMC p3 lba 8004032] RAM CRC 5b58e78e"）→ **POST /mmc/apply 连发 233 条**，`next_offset` 按 128KiB 步进 |

### 取证方法论（下次直接用）

1. **HAR 的 `_initiator` 字段**：Chrome 记录每个 fetch 的发起脚本栈（文件:行），
   一眼判定"谁发的请求"，排除/锁定页面实例。
2. **body ↔ Content-Length 对拍 + JSON 校验**：传输层自洽 ≠ 语义正确；本例
   Content-Length 精确匹配但 JSON 括号不平衡。
3. **页面资产 sha256 对拍**（HAR 里的响应体 vs 仓库 assets）可排除缓存；
   本案已做（逐字节一致），缓存理论由"无痕模式+资产一致+no-store 在头"三重证伪。
4. **客户端静默 catch 是黑洞**：`.catch(function(){})` 吞掉一切——排查页面问题
   时先给它插桩（browser-sim 的 run.js 有现成 fetch 全程插桩）。
5. **别猜 DOM**：main.js 重建 body 是运行时行为，静态 HTML 审计看不出来；
   用 diag.js 探针直接问 `getElementById`。

---

## 4b. v25 根因分析（v24 设备复测四缺陷，接手必读）

v24 设备复测**核心流首次走通**：`mmc plan armed lba=8004032 sectors=94520
confirm=APPLY-5b58e78e` → 370 块（369×131072+尾 28,536B）→
`mmc region verified crc=5b58e78e` → 但**未重启**，页面随后重试撞 `not_armed`。
HAR（475 条）逐字节取证后定性四个独立缺陷：

| # | 缺陷 | 根因（取证值） | v25 修复 |
|---|---|---|---|
| ① | 页面假完成 | main.js 在 **/result（仅 armed）后**即显示"刷写完成"；370 次 apply 在其后 17 分钟里继续跑 | /result 成功改显示 in_progress；done 态只随 apply 面板 done=1/verified=1 或设备重启出现；四条 i18n 文案改为真实语义 |
| ② | 写速度 ~48KB/s | 读调用 8 扇区 ≈0.55ms（≈9MB/s）vs 写调用 128KiB ≈2.6s——对**未擦除 NAND 区覆写**触发卡内读-擦-编 | 首 chunk 前对 [lba, lba+sectors) 一次 `block_erase`→`mmc_berase`；串口判据 `mmc region erase …` + `mmc region erased` |
| ③ | 尾块 done=1 丢失 | final 全区 CRC 回读（12,288×4KiB）>4s，listener guard 4s 窗口耗尽 → 完成后首 tick RST 掉 ready=1 连接（浏览器 status 0）；重试撞已 disarm 计划报假失败 | (a) response_ready 0→1 转换时刷新 guard 窗口；(b) 已完成计划对**自带 confirm 的重试**回放存储的 done 载荷（幂等），错误 token 仍诚实 not_armed |
| ④ | network 保存 404 | /network/set|reset 从未路由（仅 K3 httpd 层有只读 /network/info） | cmd 层新增 GET /network/info、POST /network/set|reset（setenv+saveenv，allowlist 限定 ipaddr/netmask/serverip，出厂默认同原版 failsafe 192.168.1.1/24、serverip .2）；/network/set 加入小表单捕获集 |

**速度修复注意**：驱动无 erase op 时自动退回旧覆写行为（block_erase 判空）。
**已排除**：request timeout=10s（有 ready 保护）、tcp core idle=30s/retrans=1s——
8.2s 尾块丢失与二者无关，勿再往这方向查。

## 4c. v26 根因分析（v25 设备复测两缺陷，接手必读）

v25 设备复测用户裁定“只修好了 network”：network set/reset ✓、erase 行出现 ✓
（`mmc region erase lba=8004032 sectors=94520`），但**速度 ✗（仍 ~2.65s/128KiB 块）**、
**uboot 页 ✗（/uboot/plan 22×200 armed，0 次 /uboot/apply）**。HAR
（192.168.1.1_v25.har，123 条）+ 设备驱动源码（pa220-openwrt@801717ba
`drivers/mmc/octeon_mmc.c`）逐项取证：

| # | 缺陷 | 根因（取证值） | v26 修复 |
|---|---|---|---|
| ① | 写速度仍 ~48KB/s | v25 bulk erase **已执行**仍 2.65s/块 → 排除“未擦除”归因。驱动 `mmc_bwrite`：src 未 8 对齐→4096 栈缓冲**逐扇区 bounce**；对齐→b_max=8191 直通 NDF DMA。桌面无法证实 bounce（install_base=upload_base、loadaddr 默认 0x21000000 均 8 对齐） | 判别式修复：**512KiB 8 字节对齐 staging union**（整块 memcpy+尾零填充→单次 block_write，消逐扇区路径）+ chunk 128KiB→512KiB（写调用 96→48 次）+ 每块 `write=%ums verify=%ums` 计时插桩——设备复测直接判别：write 降至几十 ms=v25 慢在未对齐路径；仍秒级=卡 program 本身 |
| ② | uboot 页 armed 后从不写 | `pollPlan` armed 分支只 `showPanel`——写循环唯一入口是按钮 click；v22 一键自动开写只覆盖了 firmware.html。字段名不匹配候选已排除（/uboot/plan install 对象与 JS 期望逐一吻合；envelope 两调用方一致） | uboot.html pollPlan armed 且未 finished → `applyChunks()` 自动开写（对齐 firmware 页语义）；showPanel 内新计划重置 `finished=false`（SPI 升级不重启，同会话可链式上传）；按钮保留为手动回退 |

**擦除组 collateral（新）**：卡报告 erase group=0x400=1024 扇区（v25 会话
“erase group is 0x400”），`mmc_berase` 把范围**向外 snap 到组界**（v25 串口
“changed to 0x7a2000~0x7b93ff”）→ 首组含 part2 尾部 448 扇区。v26 擦除前把组前缀
读存 RAM（pa220_web_mmc_head_save 512KiB union；save 失败→erase_skip=1 跳过擦除），
verified 后写回——消除 v25 起就存在的擦除数据破坏。**1MiB chunk 否决**：最坏块
~22s 逼近 30s TCP idle guard，不冒进。EMMC host 套件镜像扩到 1280KiB 三块走查，
假设备 erase 复刻 snap 语义，新断言：组前缀 229,376B 擦后必须**逐字节恢复**、
payload 尾后组内 64 扇区 0xff。

---

## 4d. v26 设备复测结果（2026-12-04，com16_v26.log + 192.168.1.1_v26.har）

**缺陷①（写速度）：设备确认修复。** 串口实测（eMMC 48MiB 镜像）：

- `mmc region erase lba=8004032 sectors=94520` → `mmc region erased (110ms)`
- `mmc head collateral saved lba=8003584 sectors=448` → 擦后 `mmc head collateral restored`
- **93 块全部走完**（92×512KiB 满块 + 尾块 159,608B=312 扇区），每块
  `write=14~15ms verify=16~17ms`（≈35MB/s；v25 为 2.65s/128KiB ≈ 48KB/s，
  **提速 ~700 倍**）——判别式结论：v25 慢因确为未对齐逐扇区 bounce 路径，
  512KiB 对齐 staging 修复成立
- `mmc region verified crc=5b58e78e` + 尾后 `replay done -- plan already complete`（幂等 replay 生效）

**缺陷②（uboot 页）：v26 未修好，根因与修复（v26b）如下。** 设备实测：
`/uboot/plan` 139 次（12 次 not_armed + 127 次 armed 410B），`/uboot/apply`
**127 次全部 `confirm=<empty>` 被拒**，0 次成功写入。v26 页面逻辑在隔离复查
下正确（host 套件全绿），但设备上跑的页面在运行时被破坏：

- **根因**：`uboot.html` 的 `<body onload="appInit('uboot')">` 触发 main.js
  重渲染 `document.body.innerHTML`，**静态 `#ubootApply` 面板被销毁**——
  这是 v24 在 firmware.html 修过的同款缺陷（ensureApplyPanel），uboot 页
  从未修。面板缺失 → `showPanel()` 第一句 `if (!panel) return` 提前返回，
  **token 永不赋值** → `pollPlan` 每次武装轮询都重触发 `applyChunks()`，
  以空 confirm 连发 127 次（与 HAR 1:1 交替、offset 恒 0x0 完全吻合）。
- **v26b 修复**（uboot.html，fsdata 已重生成）：
  1. `ensureApplyPanel()`：面板缺失时在 live DOM 重建 `#ubootApply`
     （含进度条/状态行）并重绑按钮——照 firmware.html v24 修复同款；
  2. token/windowSize 在面板检查**之前**落位（面板缺失也不丢 token）；
  3. `applyChunks(token)` 显式传 token + 空 token 守卫（拒绝空发）；
  4. `PAGE_VERSION="v26b"` 版本标记（计划行可见，便于设备取证核对页面版本）。
- **仿真验证**（tests/host/browser-sim/uboot-sim.js，jsdom 跑真实页面）：
  armed 后自动开写，24/24 块走完，服务端收到的 confirm **全为
  `APPLY-4f8abc1d`、0 空 0 错**，面板显示 `[page v26b]`、状态
  "U-Boot written and verified"。**需新 BIN 烧录后设备复测**（§7.4）。

---

## 5. 烧录与 v24 复测程序

### 5.1 产物取证（烧前必做）

```powershell
python -c "import hashlib,zlib;d=open('u-boot-octeon_pa220.bin','rb').read();print(len(d),hex(len(d)),hashlib.sha256(d).hexdigest()[:16],'%08x'%(zlib.crc32(d)&0xffffffff))"
```

预期 v24 值：**1,536,840 / 0x177348 / e62fd5467beaf4ae / aef7bb9d**（publish b974f290，比 v23 +448 B）。

### 5.2 烧录（kermit 四步，U-Boot 串口）

```
loadb 0x20000000                        ← kermit 发送 v24 BIN，完成后核对大小
sf erase 0x250000 0x200000                ← v29b 起窗口 0x200000（v24 时是 0x180000）
sf write 0x20000000 0x250000 <len>      ← len=5.1 取证的字节数（十六进制亦可）
sf read 0x23000000 0x250000 <len> && crc32 0x23000000 <len>
reset
```

`crc32` 必须回显 **aef7bb9d**（v23 是 1aa28aa2）。烧错/烧挂救砖见 §9。

### 5.3 一键流复测（v24 的验收）

1. 浏览器开 `http://192.168.1.1/firmware.html`（普通/无痕均可；v23 起 no-store 已保页面最新）
2. 选择 initramfs 文件 → 点【上传】→ 等进度完成（~36s）
3. 出现【更新】按钮 → **点一下**（唯一一次点击）→ 之后全自动：
4. **串口预期行序列**（判据）：

```
[web] mmc plan armed lba=8004032 sectors=94520 confirm=APPLY-5b58e78e   ← /result 后武装
[web] mmc region erase lba=8004032 sectors=94520                        ← ★v25：首块前 bulk erase
[web] mmc head collateral saved lba=8003584 sectors=448                 ← ★v26：擦除组前缀存 RAM
[web] mmc region erased (XXms)                                          ← erase 完成
[web] mmc apply: recv confirm=APPLY-5b58e78e offset=0x0                 ← ★决胜行：自动开写
[web] mmc apply off=0 chunk=524288 lba=8004032 write=XXms verify=XXms   ← ★v26：每块计时判别行
…（v26 起 94520 扇区=92×512KiB 满块 + 尾块 312 扇区=159,744B；offset 步长 0x80000）
[web] mmc region verified crc=5b58e78e                                  ← 全区回读 CRC 通过
[web] auto_reboot: reset follows once the apply response drains         ← 勾选自动重启时
```

5. 页面侧预期：出现绿色进度面板（"Plan armed — window [eMMC p3 lba 8004032]"）
   → 顶部保持"正在刷写"（v25 不再提前宣告完成）→ 进度条走满 →
   面板"写入完成/verified" → 设备自动重启。
6. **v26 速度判据（判别式）**：看每块 `write=%ums verify=%ums` 拆分——
   write 降到几十 ms=v25 慢因是未对齐逐扇区写路径（修复成立）；write 仍
   秒级=卡 program 路径本身慢（需继续深挖驱动写后 busy/卡模式）。
   48MiB 全程应从 ~17 分钟缩到分钟级。同时核对 `head collateral saved
   lba=8003584 sectors=448` 行与 verified 后无 FAILED。
7. **v25 network 页判据**：`/network.html` 改 IP/掩码/serverip → 保存返回 ok
   且串口 `network set ipaddr=… saved`；重置 → 串口 `network reset to factory
   defaults saved`。不生效时抓 HAR + 串口。
8. **若仍失败**：同时交付 HAR + 串口全文。串口有 `apply: recv` 行=写入器已收到
   （看后续块/校验）；无 `apply: recv` 但 HAR 有 POST /mmc/apply=传输层问题；
   HAR 连 POST 都没有=页面逻辑问题（按 §4 方法论 3-5 排查）。

---

## 6. part3 清空 → web 写入 → 引导 闭环验证（用户指定验收）

part3 是裸镜像分区，"格式化"=0xFF 覆写。清空后从 part3 引导必然失败（对照态），
此后引导成功只能来自 web 写入 ⇒ 闭环成立。part2 出厂内容不动，无风险。

```
mw.b 0x20000000 0xFF 0x400000            ← 内存填 4MiB 0xFF
mmc write 0x20000000 8004032 0x2000      ← 覆写 part3 前 4MiB（0x2000=8192 扇区）
mmc read 0x23000000 8004032 0x10         ← 读回验证
md.b 0x23000000 0x100                    ← 应全 ff
```

然后走 §5.3 一键流写入；完成（verified）后**引导 part3 = 最终裁决**：

```
mmc read 0x21000000 0x7A21C0 0x17138
bootoctlinux 0x21000000 numcores=4 endbootargs mem=0
```

> 注：D-028 已过时；这里引导的是 OpenWrt，不是 PAN-OS。

引导成功 = web 写入 eMMC 链路端到端闭环。

---

## 7. 剩余待办（优先级序）

**长期 UI 约束（用户 2026-12-04 裁定，v27 起生效，后续所有页面必须遵守）**：
1. **进度显示**：`/uboot.html`、`/firmware.html` 及后续新增页面，**不得使用
   额外线性进度条**；刷写/写入进度一律用 **uBootKit 圆形进度**
   （`.bar-circle` + `--percent` CSS 变量，见 main.js FileUploadComponent）。
2. **uboot 页**：`/uboot.html` **去掉自定义升级功能**（确认门禁输入、应用按钮、
   线性进度条），**沿用 uBootKit 页面逻辑**；服务端 /uboot/plan + /uboot/apply 契约不变。
   v28c 更正：“armed 自动开写”已删除，现在由用户点“更新 / 更新并重启”触发，在原版卡片内显示进度（apply.js）。
3. **页面布局**（2026-12-04）：显示必须遵循 uBootKit 原版，任何内容都不得出现在原版卡片之外。

1. ~~v26 设备复测~~ → **已完成（2026-12-04，§4d）**：缺陷①写速度设备确认修复
   （14~15ms/512KiB）；缺陷②uboot 页 v26 未修好（面板被 main.js 重渲染销毁→空
   confirm 127 次）。**v26b 设备复测亦已通过**（v26b.txt：24 块走完、confirm
   恒为 APPLY-050ecafa、`uboot window verified crc=050ecafa`），两缺陷全部闭环。
2. ~~**part3 闭环**（§6）~~ → **已完成（用户报告 2026-12-04）**：OpenWrt 已写入 part3，并从 part3 读进内存引导成功。
3. ~~**自动启动**~~ → **已完成（用户报告 2026-12-04）**：bootcmd 已设为 `mmc read 0x21000000 0x7A21c0 0x17138 && bootoctlinux 0x21000000 numcores=4 endbootargs mem=0`。以下为原记录：verified 后设备目前停串口等手动引导。落地方式（二选一）：
   控制台 `setenv bootcmd 'mmc read 0x21000000 0x7A21C0 0x17138 && bootoctlinux 0x21000000 numcores=4 endbootargs mem=0'` + `setenv bootdelay 3` + `saveenv`（D-028 已过时；这里引导的是 OpenWrt，不是 PAN-OS）；
   或并入 env 页能力（env 页代码已实现，见下）。
4. ~~**U-Boot 页 web 升级**~~ → **已完成（v26b 设备复测：armed→verified，crc 050ecafa，见 §7.1）**（`/uboot/plan`→`/uboot/apply`，写 SPI custom 区）：
   v26b 已修根因（ensureApplyPanel 重建被 main.js 销毁的面板 + token 前置落位 +
   空 token 守卫 + 页面版本标记，§4d）+ v25 幂等 replay + guard 刷窗；
   armed→verified 已由 v26b 设备走通（v26b.txt：24 块、`uboot window verified crc=050ecafa`）。
   以后复测的串口判据仍是 `uboot apply: recv …` / `uboot window verified crc=…`，成功后
   `sf read 0x20010000 0x250000 <len>` + crc32 对账。烧新 BIN 后先硬刷新页面（Ctrl+F5）；
   v27 起计划行不再带 `[page …]` 版本标记（PAGE_VERSION 已随自定义升级功能删除）。
5. **env 编辑页面**：~~未做~~ → **代码已实现**（main.js envManager + 7 个 /env/* 端点，WEBENV 套件覆盖），设备端随 v25 复测确认即可。
6. **装机选项** → 改由 **P3** 实现（`reports/pa220/K9/REPARTITION-DESIGN.md`）。v28c 已删除 installTarget 下拉框（它从未显示过）和 v24 的只规划不写盘的 repartition 分支（它会按一张没写入磁盘的分区表武装写入）。`"repartition":null` 字段保留在 /result 契约里。
7. K9 发布报告（K8 关闭判据见 IMPLEMENTATION.md 末尾）。

---

## 8. 工程守则（踩过的坑，勿重蹈）

**代码**
- C89/GNU89，GCC 零警告（implicit-declaration=error）；串口插桩一行一事件，`[web]` 前缀
- 响应头加字段前必须复核 `HTTP_HANDLER_HEADER_CAPACITY`（v23 的 no-store 就撑爆过 192）
- 契约断言要**结构级**（mc_json_balanced 之类），子串断言对"CL 自洽的损坏 JSON"失明
- `Connection: close` 逐响应硬编码是**事实**（http_handler.c:719）——浏览器每请求一连接，
  slot 在 LISTEN/ESTABLISHED/TIME_WAIT 循环，state 8 接管（`supersedes … adopting`）=正常形态；
  不要按 keep-alive 建模，不要把 state 8 当缺陷
- 改 assets 页面必重跑 `scripts/generate-pa220-fsdata.py` 并记录新 sha256；改页面后用 `tests/host/web-emu` 在浏览器里跑一遍（见其 README）；
  改 C 必过全套件 + 双 sanitized
- main.js 是冻结前端：不修改；其 `body.innerHTML` 重建行为是所有"静态 DOM 消失"问题的第一嫌疑
- 产物谱系：主（较大）annotation = PRODUCT 构建 = 可烧；十六进制程序化复核

**流程**
- 证据驱动：每轮设备实测 = HAR + 串口全文；判读按 §4 方法论
- 不要用单一未证实理论解释多版本共性失败（缓存理论教训：无痕模式+资产 sha 对拍即可证伪）
- 服务运行贯穿 apply 全程；控制台命令在 verified 之后才可并发使用；设备读回一律
  `0x23000000` 暂存再 crc32；TFTP GET 只收 uImage/FDT/ELF（裸 BIN 拒收=设计，用
  `cp.b` 剥头或改走 kermit/USB）
- K8 决胜判据：`[web] …apply: recv`；confirm 令牌 `APPLY-5b58e78e`（=RAM CRC）；
  INFLIGHT_MAX=8；MSS≤1460

---

## 9. 救砖通道

U-Boot 本体在 SPI custom 区。若烧挂（串口无输出/启动失败）：
1. **首选**：PA-220 OEM 救援流程进入原厂 U-Boot（若有外部可引导介质/恢复镜像，参考 `raw_spi_*.bin` 全量 dump 回写 `sf write 0x0`）
2. kermit：`loadb 0x20000000` 发新 BIN → `sf erase 0x250000 0x200000`（v29b 起窗口 0x200000；v29 及更早的 bin 都小于 0x180000，同样适用） → `sf write 0x20000000 0x250000 <len>` → `sf read 0x23000000 0x250000 <len>` + crc32 对账 → reset
3. USB：`usb start` → `fatload usb 0:1 0x20000000 <file>` → 同上
4. TFTP：仅收 uImage 包装（magic 0x27051956）——`tftp 0x21000000 uboot.uImage` 后 `cp.b 0x21000040 0x20000000 <len-64>` 剥头再写

---

## 10. K8 关闭判据清单（当前勾选状态见 IMPLEMENTATION.md）

- [x] eMMC 写入执行器 host 走查 + 回归绿（EMMC 55/0）
- [x] 页面永不写入根因定案并修复（v24，两层缺陷，浏览器级 A/B 证明）
- [x] **v24 设备一键流复测走通**（§5.3；370 块写入 → `mmc region verified crc=5b58e78e`）
- [x] part3 web 写入 → part3 引导成功（用户报告 2026-12-04）
- [x] 自动启动落地（§7.3；用户报告 2026-12-04，bootcmd 见 §0）
- [x] U-Boot 页 armed→verified 设备走通（§7.4；v26b，`uboot window verified crc=050ecafa`）
- [ ] 设备 eMMC 安装实测成功、断电重启进 OpenWRT
- 完成后进 K9（发布报告）。
