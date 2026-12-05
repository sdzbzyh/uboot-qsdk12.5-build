# PA-220 接续文档（2026-12-05 v34，会话 8dd2788f 更新）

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

## 1. 当前状态（v34，2026-12-05）
| 项目 | 值 | 证据 |
|---|---|---|
| 本会话分支 | `arena/8dd2788f-uboot-qsdk12-5-build`（基于 `arena/fceca22a-…` 的 82f65e49） | git ls-remote |
| 主线 | `arena/c9552be4-uboot-qsdk12-5-build` @ `45c07fbd`（未快进）；PR #1 不合并 | git ls-remote |
| 设备上运行的 U-Boot | **v33**（CI 47490645992，sha256 `771feef945e3ee340f4df2930e7a62067def4d94f19765cd26a3627a54b83a19`，1,588,488 B，窗口余量 508,664 B，发布提交 304102d5） | 用户报告 |
| 设备 eMMC | 出厂 8 分区表未动；**p3 = OpenWrt ext4 根文件系统**（去掉 `64bit`），内核 `p3:/boot/vmlinux.oct3-mp`（root 已改成 p3），由 `scripts/pa220-install-p3` 安装，用户确认能启动 | 用户报告 2026-12-05 |
| 设备 bootcmd | `ext4load mmc 0:3 0x21000000 /boot/vmlinux.oct3-mp && bootoctlinux 0x21000000 numcores=4 endbootargs`（按 K10/P3-INSTALL.md 手动设置；未逐字核对） | 未验证 |
| **v34（已构建，未上机）** CI 47502737190，sha256 `150b9aad49f2ff9f4421277d69a097f579540dd7fe835eb2c66bd7c26ee27618`，1,602,856 B，crc32 `185bc3dd`，余量 494,296 B（发布提交 ec0753d0）；实机测试清单 `reports/pa220/V34-DEVICE-TEST.md` | B1 擦除不越界；A1–A6 系统扫描 / 启动管理页（`/boot.html` + `bootmgr.js`）/ `pa220boot` / 默认 bootcmd 回退 p3（补丁 0019）/ 安装页文件系统保护；C 串口分级 `pa220_web_log`；logo 原件移到 `assets/brand/panw/`。详见 IMPLEMENTATION.md v34、`doc/PA220.md`“当前状态” | git log；8 组测试 |
| 收尾清单 | `reports/pa220/WRAPUP-CHECKLIST.md`：A7 暂不做；**D 上机验证放最后** | — |
| v34 实机问题 | T4 启动管理页 “Failed to fetch” + 串口 `Failed to mount ext2 filesystem...`：块设备 `log2blksz` 未设置（ext4 驱动越界读）+ 每次读扇区都完整重新初始化 eMMC。已在 v34b 修复（见 IMPLEMENTATION.md “v34b 修复”）。**v34b 已构建**：CI 47506607320，sha256 `64579c7d5add2832ce60869253664d6b2eca7db7abab08b5f27da3f1f5be2bb0`，1,603,080 B，crc32 `a1423af7`，余量 494,072 B（构建提交 5679ad0e，发布提交 a1c6e156）。用户已退回 v33，无日志；症状补充：出问题后环境变量页空白（与内存被冲坏一致） | 用户 2026-12-05 |
| v34b 实机 T0–T7 | 全部通过（T0 第一轮 emmc-a 被 4 s 空闲保护断开后重做；T1 清单核对长度写错，已改）。结果见 `reports/pa220/V34-evidence/RESULTS.md`。据此做了 v34c：零窗口探测、保存环境变量和 SPI 探测的驱动输出收进捕获、启动管理页对“无 root= 内核”给出提示（IMPLEMENTATION.md “v34c”），**暂不构建**：用户 2026-12-05 决定先在 v34b 上做完 T8–T11，有新问题一起改，再统一构建（v34c 或更高）。T8–T11 由用户另找时间做 | 用户 2026-12-05 |
| 下一步 | 0）~~构建 v34b、更新 `V34-DEVICE-TEST.md`~~（已完成）；0b）等用户回传 T8–T11（v34b 上测），合并修改后再请求构建，然后更新清单固件信息，**同时更新 T1 的十六进制长度、crc、构建时间**；1）~~构建 v34~~（已完成）；2）用户按 `V34-DEVICE-TEST.md` 上机验证（T0–T11），根据回传修复；3）U-Boot 完成后进入 OpenWrt 定制；4）仓库整理：私有构建仓库（不含工作痕迹）+ 公开发布仓库（只有截图和用法） | 用户 2026-12-05 |

v30 及更早的固件 sha256 / 窗口数据见 §4 版本谱系和 IMPLEMENTATION.md 对应小节。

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
| v34 | bdd08cae + efb2d26f + 15191605 | B1 擦除不越界；A1–A6 p3 系统适配与启动管理页；`pa220boot`；补丁 0019；C 串口分级；logo 搬迁 | **47502737190 / 150b9aad**（发布提交 ec0753d0，1,602,856 B，余量 494,296 B） | 未验证 |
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
- ~~待办：统一精简串口输出~~ → v34 已做（`pa220_web_log` 0/1/2，默认 0，见 doc/PA220.md“串口输出”）。
- OpenWrt 只装 p3（2026-12-05）：`scripts/pa220-install-p3`，说明见 `reports/pa220/K10/P3-INSTALL.md`，用户已确认能启动。
- v32 实测（2026-12-05）：备份 2,367,691 B/s；U-Boot 写入 14,188 ms（erase 4585 / write 3306 / verify 2266）。→ v33，见 IMPLEMENTATION.md v33。
