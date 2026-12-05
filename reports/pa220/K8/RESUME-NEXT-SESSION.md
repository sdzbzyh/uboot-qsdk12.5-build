# PA-220 接续文档（2026-12-05，会话 8dd2788f 更新）

> 所有结论都经远端仓库或 GitHub Actions 记录核对过。证据列中写“用户报告”的，表示来自用户贴出的输出。
> 现行规则见根目录 AGENTS.md。本文给出当前状态和下一步。历史细节见 `reports/pa220/K8/IMPLEMENTATION.md`（逐版本）和 `reports/pa220/HANDOVER.md`（导航 + 设备事实）。

## 0. 工作规则（摘要，完整版见 AGENTS.md）
- 需要核实时直接调用工具，最多一次；查不到就标“未验证”，继续往下做。
- 同一动作失败 2 次就停止，把原始错误贴给用户。
- 每个里程碑单独提交并推送本会话分支；推送后确认 `git ls-remote` 等于本地 HEAD。
- 只暂存本次改动的文件；不强制推送；不合并 PR #1。
- 推送前跑 `pa220-p5-2c-octeon.yml` 里的 8 组测试。本机可以用下面这段循环（`S=.sh`、`P=.py` 是为了避免在命令里直接写扩展名）：
  ```
  S=.sh; P=.py; T=tests/host
  for c in "bash $T/http_lifecycle/run$S" "bash $T/http_lifecycle/run-service-sanitized$S" \
           "bash $T/http_lifecycle/run-timewait-sanitized$S" "bash $T/pa220_dhcpd_core/run$S" \
           "bash $T/pa220_dhcpd_adapter/run$S" "sh $T/pa220-command-dispatch/run$S" \
           "python3 $T/pa220-cli-hooks/run$P" "bash $T/pa220-ubootenter/run$S"; do
    $c >/tmp/g.log 2>&1 && echo "PASS $c" || echo "FAIL $c"; done
  ```

## 1. 当前状态
| 项目 | 值 | 证据 |
|---|---|---|
| 本会话分支 | `arena/8dd2788f-uboot-qsdk12-5-build`（基于 v28 分支 `arena/fceca22a-…` 的 82f65e49） | git ls-remote |
| 主线 | `arena/c9552be4-uboot-qsdk12-5-build` @ `45c07fbd`（还没有快进到 v28c） | git ls-remote |
| **最新可烧录固件（v30 = P3 + v29b + R 阶段）** | `artifacts/pa220/builds/latest/u-boot-octeon_pa220.bin`：sha256 `d62c55d08289a0c2f0fee57b713d01b63f2d1724e206153836d9b971439d1c68`，1,575,912 B（0x180BE8），stage2 五门全过（hcrc 0xc600b52f，dcrc 0xeaf95bdf）。**超过旧窗口 0x180000 共 3,048 B**，新窗口 0x200000 余 521,240 B。RAM 测试版 sha256 `5e19d06a…`，1,572,744 B | CI run **47463718481**（构建 `6d58def9`，发布提交 `ba7e94e5`）；本机复算 sha256 + `octeon-header-decode.py` |
| 上一版（v29 = P3） | sha256 `df548e471203b661d8ad6c0315ade40be86c10d050aa23d7802dc4334da126d5`，1,561,576 B（0x17D3E8），stage2 五门全过（magic / hcrc / board 20021 / len / dcrc 0x6d6c31b3），离旧窗口上限 0x180000 还有 11,288 B | CI run **47459398249**（构建 `ce55ba11`，发布提交 `6c5c92ef`）；本机复算 sha256 + `reports/pa220/K7/octeon-header-decode.py` |
| 上一版（v28c） | `artifacts/pa220/builds/latest/u-boot-octeon_pa220.bin`：sha256 `55178e5301618d94a40711a6cc08de4bb58ab9c464561e53d995a3cc4006479f`，1,545,672 B，crc32 `01b7df6c`，离 SPI 窗口上限 0x180000 还有 27,192 B | CI run **47356050909**（构建 `714082f2`，发布提交 `23e53002`）；本机复算 sha256；与 CI 主 annotation（较大的 PRODUCT 构建）一致 |
| 上一版可烧录固件 | sha256 `ef321026dafeb1fb…`（v27 + 网页终端 + MAC，run 47287839435） | Actions API |
| 设备上实际运行的 U-Boot | v30（页脚 “U-Boot 2013.07 (Build time: Dec 05 2026 - 01:50:43)”） | 用户报告 2026-12-05 |
| **v31（已烧录，用户实测 OK）**；v32 未构建 | 网页终端修复、GD 标志撞位、MAC 基址+数量、分区卷标、logo/页脚、MMC 备份多块读 + 串口测速，详见 IMPLEMENTATION.md v31。CI 47475581438 → sha256 98894465…，头 hcrc/dcrc/board 20021/itype 3 已核对。下一步：烧录验证；收集备份测速数据（curl + Wireshark）后再调 TX | 本会话 |
| 设备 eMMC 状态 | 未重新分区（出厂 8 分区，见 HANDOVER §1）；OpenWrt initramfs-kernel 原始镜像在 p3 | 用户报告 |
| 设备 bootcmd | `mmc read 0x21000000 0x7A21c0 0x17138 && bootoctlinux 0x21000000 numcores=4 endbootargs mem=0` | 用户报告 |
| 进度 | P1 ✅；P2 ✅（v28b）；页面重做 + 全页面审查 ✅（v28c，已构建）；P3-0 ✅（并入 v28c）；**P3-1 ~ P3-5 ✅（代码 + host 测试 + 模拟器浏览器流程；未构建、未上设备）**；v29 已构建（用户同意）；**v29b（未构建）**：SPI U-Boot 窗口扩大到 0x250000 + 0x200000，后端在 `/result` 和 apply 检查镜像不越窗；**R 阶段（未构建）**：R-a TCP 32 KiB 接收窗口 + `inflight_len` u8 截断修复 + 布局表 custom 行 0x200000（c6a010da）；R-b 备份页整盘镜像写回（`/restore/*` + `restore.js`，见 K9 §8）。**v30 已构建（CI 47463718481）。下一步：设备测试 v30（K9 §9，含第 7 项整盘写回）** | git log |

## 2. v28c 包含什么（详见 IMPLEMENTATION.md v28c 小节）
- firmware / uboot / initramfs 页改为 uBootKit 原版空壳；`apply.js` 在原版卡片内完成 plan → 令牌 → apply，圆形进度，原版完成态。写入只由用户点击触发。
- main.js 只把 `continue()` 和刷写文案恢复成上游原文。
- 修复：U-Boot“更新并重启”生效；initramfs 接受 MIPS ELF，启动命令顺序修正；env 页的添加 / 删除；网页终端命令列表不再截断；`json_string` 偏移 bug；`/index.html`；`/api/storage` 非法 JSON。
- 安全：`/result` 拒绝任何与出厂 part2 [3968, 8004032) 重叠的目标；删除 v24 的 repartition 分支（它会按未写入磁盘的表武装写入）。
- 删除死代码：http_handler.c 的 ptable/cdt 分支、`tests/host/browser-sim/`。
- 新工具：`tests/host/web-emu/`（真实后端模拟器 + 无头 Chromium 审查脚本，见其 README）。
- 设备验证清单（烧录后建议按顺序做；烧录后先 Ctrl+F5 刷新页面）：
  1. U-Boot 页“更新”：卡片内圆形进度走完 → “更新完成” + “当前仍处于 U-Boot Web 恢复模式”；串口 `uboot window verified crc=…`。
  2. 固件页“更新”（默认目标 p3）：串口 `mmc plan armed lba=8004032`，`mmc region verified crc=5b58e78e`。
  3. “更新并重启”两页各一次：校验通过后才复位。
  4. 加载 Initramfs：显示“启动成功”，串口 `booting initramfs: bootoctlinux 0x… numcores=4 endbootargs mem=0`。
  5. 环境变量页添加 / 删除；网页终端输入 `help`。

## 3. P3 状态与下一步
- 设计与实现记录：`reports/pa220/K9/REPARTITION-DESIGN.md`（r3；§2.1 实际流程，§3 接口，§6 步骤状态，§8 整盘写回 + 速度优化候选，§9 设备测试清单）。
- 用户 2026-12-04 指示：完成整个 P3；**构建之前先出报告、维护文档，并询问是否开始构建**；整盘写回放在最后（R 阶段），读写速度优化一并放在 R 阶段。
- 已完成（未构建）：
  - 后端（`cmd_pa220_web.c`）：`/repart/plan`、`/repart/apply`（`pa220_web_repart_*`）；`/result` 的 `set_bootcmd`（仅 ELF，校验通过后、自动重启前执行，`bootcmd_state` 回报）；擦除终点向下对齐到 group 边界（不再擦到下一个分区）；part2 保护按实时表（`pa220_web_factory_p2_present`）；`/api/storage` 新增 `p2_protected`、`image_sectors`、`image_bootable`。
  - 页面（`assets/pa220-fsdata/apply.js`，fsdata 已重新生成）：firmware 卡片内“安装选项”（目标分区、bootcmd、重新分区面板）。main.js 未改。
  - 测试：`test_repart.c`（78 项，已入 `run.sh`）；`test_emmc.c` 更新到新擦除规则 + bootcmd（77 项）。8 组全部通过，gnu89 零警告。
  - 模拟器：真实出厂 MBR + EBR，真实分区扫描，group 擦除；`EMU_BUILD_ONLY=1`；新审查脚本 `tests/host/web-emu/audit/repart.js`。
- 体积：v29 实测 1,561,576 B，比 v28c 增加 15,904 B，余量 11,288 B。用户 2026-12-04：**不需要为了窗口上限精简页面脚本**，改为扩大擦除窗口 → v29b 窗口 0x200000（[0x3D0000, 0xE00000) 在两份 SPI dump 里全为 0xFF；K7 反汇编：stage2 只限制镜像起点 < 0x600000，不限长度）。AGENTS.md 规则已同步。
- R 阶段：两个问题用户已于 2026-12-05 答复（授权改 TCP 核心和布局表；写回放备份页），均已实现，见 K8 IMPLEMENTATION.md “R 阶段”和 K9 §8。以下为当时的分析，保留备查：
  1. 上传速度瓶颈在 TCP 核心：`TCP_CORE_RX_CAPACITY 4096`（`u-boot/include/net/tcp.h`），ACK 在应用读走数据之前发出，只通告约 2.6 KB 窗口 → 每个往返最多 1–2 个段，约 1.3 MB/s。提速必须改 `tcp.h`/`tcp.c`，与 AGENTS.md“后端只改 cmd_pa220_web.c”冲突，需用户授权。同理 `u-boot/net/pa220_storage_uboot.c` 的 SPI 布局表 custom 行（备份页用）仍是 0x180000，改成 0x200000 也需授权。
  2. 整盘写回的页面放在哪里（main.js 冻结，新增侧边栏入口不属于“与原版对齐”）。
- 关键事实：原作者（sdzbzyh/pa220-openwrt）的持久化安装把 root 写死为 `/dev/mmcblk0p2` 并要求“没有 p3”，需要 mkfs，U-Boot 做不到。所以 P3 做的是“原始镜像写入用户选择的分区 + 按 LBA 引导 + 可选的受保护重分区”；持久化安装仍走“加载 Initramfs → pa220-install”。

## 4. 版本谱系（v24 之后）
| 版本 | 提交 | 内容 | CI / 固件 | 设备验证 |
|---|---|---|---|---|
| v24 | d8d8e524 | 修复网页永不写入 | 47077269742 / e62fd546 | 通过 |
| v25 | 69f2d1d5 | 真实完成提示、bulk erase、network 端点 | 47095841912 / 38d923cb | network 通过 |
| v26 | 3d557c7d | 512 KiB 对齐 staging，速度约 35 MB/s | 47136089174 / aa960d72 | 速度通过 |
| v26b | 4100fd2b | uboot 页 ensureApplyPanel + token 守卫 | 47246377594 / 48af5f65 | 通过（crc 050ecafa） |
| v27 | cc366bf2（文档 bdae0f19） | 圆形进度；uboot 页去掉自定义升级功能 | 未单独构建 | 未验证 |
| — | c82e78fc | 网页终端 + MAC 管理 | 47282328535 失败（cli-hooks） | — |
| — | c82f981e | 测试桩 cmd_tbl_s 的 usage 字段挪到 cmd 之后 | 47287839435 成功 → 45c07fbd / ef321026 | 未验证 |
| v28 | 1bf96c92 | initramfs / ptable / cdt | 未构建 | 不可烧录，已被 v28b 取代 |
| v28b | 2cb86388 | 删除 cdt；ptable/cdt 上传类型一律拒绝，不写盘 | 未单独构建 | — |
| **v29（P3）** | 74878502 + ce55ba11 | 重分区 + 目标分区 + bootcmd + 擦除终点修正 | **47459398249 / df548e47**（发布提交 6c5c92ef） | 未验证 |
| v29b | 1ff65613 | SPI 窗口 0x200000 + 越窗检查 | 未构建 | — |
| R-a | c6a010da | TCP 32 KiB 接收窗口、inflight_len 修复、布局表 0x200000 | 未构建 | — |
| **v30** = R-b | 6d58def9 | 备份页整盘镜像写回（含 v29b、R-a） | **47463718481 / d62c55d0**（发布提交 ba7e94e5） | 未验证 |
| **v31** | 8c60cdc2 | 网页终端 / MAC / 分区卷标 / logo 页脚 / 备份多块读 + 测速 | **47475581438 / 98894465**（发布提交 35a09866，1,587,432 B，窗口余量 509,720 B） | 未验证 |
| v32 | 8059eabe + 本次提交 | 备份发送滑动窗口；U-Boot 写入 64 KiB 块擦除 + 只探测一次 SPI + 写入耗时汇总 | **47480004396 / 58928636**（发布提交 7c1ac1bc，1,588,008 B，余量 509,144 B） | 未验证 |
| v33 | 8fa686ea + 2db73eed | CLI 空闲轮询一次收完队列（原每毫秒一帧）；CRC32 查表；eMMC / U-Boot 写入不再逐块重算整镜像 CRC；bootcmd 先启动硬盘系统（p1 /vmlinux.oct3-mp）；拒绝 sysupgrade tar | **47490645992 / 771feef9**（发布提交 304102d5，1,588,488 B，余量 508,664 B） | 未验证 |
| **v28c** | dc1a1705 + 714082f2 | 刷写显示按原版；审查修复；part2 保护；删除死代码 | **47356050909 / 55178e53**（发布提交 23e53002） | 未验证 |

## 5. 已知的坑（都已发生过）
- main.js 会重绘页面（`body.innerHTML`），页面里的静态面板会被销毁。新 UI 要在 appInit 之后由脚本创建，或者包装 FileUploadComponent 的原型方法（apply.js 的做法）。
- 改测试桩的结构体会影响其他测试组（c82e78fc 就是这样失败的），所以要跑全部 8 组测试。
- 不同 Python 版本只会让 pa220_fsdata.c 的 gzip 头中 OS 字节不同，属于正常现象。
- 子串断言看不出 JSON 结构错误：`/api/storage` 的 `]}]` 存在了很久都没被发现。新接口的测试要断言结构，或者整体解析。
- 十六进制要用工具算：p3 曾被写成 0x7A2420（正确是 0x7A21C0）。
- `tests/host/http_handler/`（不在 8 组之内）在 HEAD 上就有 30 个失败，已过时，不要被它误导。
- cli-hooks 组编译时有 6 条 missing-initializer 警告，来自它自己生成的测试代码，原来就有。
- 一个会话只能推送自己的 `arena/<id>` 分支；CI 构建成功后会往该分支推一个发布提交，本地继续工作前要先 `git fetch` 再 `git merge --ff-only`。

## 6. 备份测速基线（v30，用户 2026-12-05 实测）
- curl 64 MiB raw:mmc：49.5 s，1,355,600 B/s；PC Realtek PCIe GbE 千兆，Win10 专业工作站版。
- 抓包（以太网 = dumpcap 接口 8）：设备数据包 49,154 个，间隔 >2 ms 的停顿 8,218 次 ≈ 64 MiB / 8 KiB（每读一块停一次，平均约 6 ms）；PC ACK 平均 0.1 ms；仅 1 次 zero window。结论：瓶颈是 v30 每 8 KiB 16 次单扇区读，不是网络。v31 已改 32 KiB 多块读；v31 实测后若仍是“发完再读”的串行停顿，下一步做读盘与发送重叠（双缓冲）或加大 INFLIGHT。
- v31 实测（2026-12-05）：72.3 s，928,801 B/s；串口 storage read 2202 ms / 71686 ms；ACK RTT 3.4 ms。→ v32 滑动窗口，见 IMPLEMENTATION.md v32。
- 待办（用户 2026-12-05）：功能定型后统一精简串口输出（默认只留关键事件，`pa220_web_log` 0/1/2）。
- OpenWrt 只装 p3（2026-12-05）：`scripts/pa220-install-p3`，说明见 `reports/pa220/K10/P3-INSTALL.md`，未上机。
- v32 实测（2026-12-05）：备份 2,367,691 B/s；U-Boot 写入 14,188 ms（erase 4585 / write 3306 / verify 2266）。→ v33，见 IMPLEMENTATION.md v33。
