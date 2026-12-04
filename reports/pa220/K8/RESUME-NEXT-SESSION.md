# PA-220 K8 接续文档（2026-12-04，审查会话核实）

> 所有结论都经远端仓库或 GitHub Actions 记录核对过。证据列中写“用户报告”的，表示来自用户贴出的输出。
> 现行规则见根目录 AGENTS.md（同日重写）。本文给出任务优先级。

## 0. 工作规则（摘要，完整版见 AGENTS.md）
- 需要核实时直接调用工具，最多一次；查不到就标“未验证”，继续往下做。
- 同一动作失败 2 次就停止，把原始错误贴给用户。
- 每个优先级做完单独提交并推送本会话分支；结束前确认 `git ls-remote` 等于本地 HEAD。
- 只暂存本次改动的文件；不强制推送；不合并 PR #1。
- 按 P1 → P2 → P3 的顺序做。**做完 P1 后先停下，向用户汇报，等确认再做 P2。**

## 1. 当前状态
| 项目 | 值 | 证据 |
|---|---|---|
| 主线 | `arena/c9552be4-uboot-qsdk12-5-build` @ `45c07fbd` | git ls-remote |
| v28 分支 | `arena/fceca22a-uboot-qsdk12-5-build` @ `1bf96c92`（父提交 45c07fbd），其上还有 AGENTS.md 和本文档的提交 | git ls-remote |
| 最近一次成功的固件构建 | run 47287839435，构建的是 `c82f981e`；`45c07fbd` 是这次 run 自动提交的发布提交 | Actions API |
| 当前可烧录固件 | sha256 `ef321026dafeb1fb…`，1,548,392 B，crc32 `aa504280`。内容：v27 + 网页终端 + MAC 管理，不含 v28 | 下载复算 |
| 设备上实际运行的版本 | 未知（最后一次确认的是 v26b，crc 050ecafa） | 用户报告 |
| v28 | 本机 8 组测试通过；未构建；**不可烧录**，已被 v28b 取代 | 用户报告 |
| v28b | 删除 cdt、移除 ptable 直接写盘；本机 8 组测试通过；未构建 | 会话 8dd2788f 本机运行 |
| v28c | 刷写页面按原版重做（apply.js，在卡片内显示进度）；U-Boot 自动重启、initramfs、env 添加/删除、网页终端 cmdlist、/index.html 修复；本机 8 组测试通过；未构建 | 会话 8dd2788f 本机运行 |
| 进度 | P1 ✅（e0ae5270 + afc4dc0d）；P2 ✅（v28b）；页面审查 ✅（v28c，见 IMPLEMENTATION.md v28c 小节；待用户快进主线并触发构建）；下一步 P3 | git log |

## P1（最优先）：处理过时内容 —— ✅ 已完成
目的：让后续会话不再被互相冲突的旧规则卡住。只改文档，不改代码。

1. **AGENTS.md**：已由用户提交新版。只需要核对它确实是现行版本（标题含“2026-12-04 重写”）。
2. **给历史文档加横幅**：在下列文件第一行之前插入下面这段原文，正文一字不改：
   ```
   > **历史文档（最后更新 YYYY-MM-DD）。** 其中的状态、分支名和“不得 / 必须 / 禁止”只对当时的阶段有效，不是现行规则。现行规则见根目录 AGENTS.md，当前任务见 reports/pa220/K8/ 下最新的 RESUME 接续文档。
   ```
   YYYY-MM-DD 用该文件最后一次提交的日期（`git log -1 --format=%ad --date=short -- <文件>`）。
   需要加横幅的文件：
   - doc/pa220/ 下：EXECUTION-CONTEXT、CURRENT-REQUIREMENTS、DECISIONS、ROADMAP、FEATURE-MATRIX、PROJECT、COMPLETION-PLAN、README、P4-PLAN、P6-PLAN、P7-PLAN、TEST-PLAN、WEB-UI-DESIGN、SOURCE-REFERENCE-MAP（均为 md）
   - doc/ 下：PA220-MAINTENANCE（md）
   - reports/pa220/P4-7/ 下：WORK-STATUS（md）
3. **reports/pa220/HANDOVER.md**：
   - §0 状态表改成指向本文 §1，只保留一行“当前状态见 reports/pa220/K8/ 下最新的 RESUME 接续文档”；
   - §3 谱系补上 v27 / c82e78fc / c82f981e / 45c07fbd / v28（内容照抄本文 §2）；
   - §7.4、§10 中已经完成的项打勾：v24 一键流设备复测、v26b U-Boot 页 armed→verified；
   - §6 / §7.3 里用到 bootoctlinux 的地方，加一句注释：“D-028 已过时；这里引导的是 OpenWrt，不是 PAN-OS”。
4. **reports/pa220/K8/IMPLEMENTATION.md**：约 852 行的 `71abc2f0` 改为 `cc366bf2`；v27 小节末尾补一句“v27 未单独构建，随 c82f981e 在 run 47287839435 中首次构建（固件 ef321026）”。
5. 提交说明用 `docs(pa220): mark stale docs historical; sync HANDOVER/IMPLEMENTATION`，推送后向用户汇报并**停下**。

## P2：修正 v28（用户 2026-12-04 的决定）—— ✅ 已完成（v28b，见 IMPLEMENTATION.md v28b 小节）
1. **删除 cdt**（PA-220 上没有任何代码读取 SPI 0x400000，这个功能没有作用）：
   - 删除 `assets/pa220-fsdata/cdt.html`；
   - 删除 main.js 侧边栏里的 cdt 条目，以及 generate-pa220-fsdata.py ASSET_MAP 里的 cdt 条目；
   - 删除 cmd_pa220_web.c 中的 `PA220_WEB_CDT_BASE`、`PA220_WEB_CDT_CHUNK`、`pa220_web_build_cdt_result` 和上传类型 "cdt" 的分派（约 1815 行）；
   - 删掉 test_ptable_cdt.c 中 cdt 相关的用例，调整 run.sh；
   - 重新生成 pa220_fsdata.c。
2. **移除 ptable 的直接写入**（它会在 `/result` 当场从 LBA 0 写入整个上传文件，可能覆盖 part2 回滚通道）：
   - 删除 `pa220_web_build_ptable_result` 中的写盘路径，以及上传类型 "ptable" 的分派（约 1813 行）；
   - 删除 ptable.html 和对应的侧边栏、ASSET_MAP 条目。分区功能改由 P3 在装机流程中实现，不另设页面；
   - 测试改为断言：上传类型 "ptable" 被拒绝，并且不会产生任何写盘调用。
3. initramfs（只在内存中引导）保留不动。
4. 跑全部 8 组测试 → 提交 `fix(pa220): drop cdt, remove raw ptable write (v28b)` → 推送 → 请用户快进主线并触发构建。

## P3（后续）：装机流程中的重分区与目标分区（用户需求，先出设计，确认后再实现）
**需求：** 用户可以选择：① 是否重新分区；② 如何分区（分区数量、大小）；③ 把系统安装到哪个分区。

**已有基础（只做规划，从未写盘）：**
- （v28c 起）firmware.html 原有的 `installTarget` 下拉框从未真正显示过（main.js 重绘时被销毁），已随页面重做删除；main.js `continue()` 已恢复成上游原文，不再提交 `target`。后端 `/result` 仍然接受 `target` 字段（缺省为 part3）。P3 要在原版卡片里加选项，需要通过 apply.js 的包装来实现；
- 模拟器 `tests/host/web-emu/` 可以用来在浏览器里端到端验证 P3 页面；
- `/result` 支持 `mode=repartition` 和 `sizes` 字段；`pa220_web_build_repartition_table` 生成拟议的分区布局，响应里返回 `"repartition":{"proposed":true,…}`。

**设计约束（写进设计文档）：**
- 写入流程沿用 K8 模式：plan → 页面展示新旧分区表对比 → 确认令牌 → apply → 回读校验。
- 默认保留 part2（出厂 sysroot）。只有用户在页面上明确勾选“允许覆盖 part2”时，才能动它。
- 先写分区表并回读校验，再写系统镜像；目标分区必须完全落在新分区表的范围内。
- 进度用圆形进度。
- 交付物：先提交设计文档 `reports/pa220/K9/REPARTITION-DESIGN`（扩展名 md），等用户确认后再写代码。
- **状态（会话 8dd2788f）：设计文档已提交，待用户确认 §7 的 Q1–Q6。** 设计中发现两个现存隐患（手工 POST `target=2`，或 `mode=repartition`，会武装一个落在 part2 内的写入），建议作为 P3-0 先修。

## 2. 版本谱系（v24 之后）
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
| v28b | 见 git log（`fix(pa220): drop cdt, remove raw ptable write (v28b)`） | 删除 cdt；ptable/cdt 上传类型一律拒绝，不写盘 | 未构建 | 未验证 |
| v28c | 见 git log（`fix(pa220): uBootKit flashing display + page audit fixes (v28c)`） | 刷写显示按原版；U-Boot 自动重启；initramfs ELF + 命令顺序；env 列表；cmdlist；/index.html | 未构建 | 未验证 |

## 3. 已知的坑（都已发生过）
- main.js 会重绘页面，静态面板会被销毁。
- 改测试桩的结构体会影响其他测试组（c82e78fc 就是这样失败的），所以要跑全部 8 组测试。
- 不同 Python 版本只会让 pa220_fsdata.c 的 gzip 头中 OS 字节不同，属于正常现象。
- 当前固件离 SPI 窗口上限还有约 24 KB；网页升级没有拦截超大镜像（用户决定暂缓处理）。
- 一个会话只能推送自己的 `arena/<id>` 分支。
