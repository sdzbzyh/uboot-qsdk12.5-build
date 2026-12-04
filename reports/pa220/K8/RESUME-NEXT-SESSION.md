# PA-220 K8 接续文档（2026-12-04，审查会话核实）

> 本文所有结论都经远端仓库或 GitHub Actions 记录核对过。证据列中写“用户报告”的，表示来自用户贴出的输出。
> 本文件取代 HANDOVER.md §0/§7/§10、EXECUTION-CONTEXT.md、AGENTS.md 中与之冲突的内容（见 §6）。

## 0. 先读这一节：工作规则
1. **需要核实时直接调用工具，最多一次。** 不要在思考里反复确认“要不要查”。查不到就标“未验证”，继续往下做。
2. 同一个动作失败 2 次：停止，把原始错误贴给用户，等用户决定。
3. 每完成一个子步骤就提交并推送；结束前确认 `git ls-remote` 的结果等于本地 HEAD。
4. 不强制推送，不合并 PR #1（它的 head 是整条分支，合并会把取证大文件灌进 main）。
5. 只推送本会话自己的 `arena/<id>` 分支，由用户快进同步到主线（§1）。
6. 只暂存本次改动的文件，不要用 `git add -A`。
7. 不整篇读取超过 200 KB 的文件，只用 grep/head 检索。包括：`*.har`、`*.log`、`*disassembly*`、`PA220-Test/`、`reports/**/evidence/`。`u-boot/net/pa220_fsdata.c` 是生成文件，看差异只用 `--stat`。
8. 给用户的命令里，文件扩展名放进变量（如 `SH=.sh`），避免聊天界面把 `run.sh` 之类的文件名改写成链接。

## 1. 分支模型与当前状态
| 项目 | 值 | 证据 |
|---|---|---|
| 主线分支 | `arena/c9552be4-uboot-qsdk12-5-build` | PR #1 head；CI 一直在这里构建 |
| 主线 HEAD | `45c07fbd`（CI 发布固件） | git ls-remote |
| v28 所在分支 | `arena/fceca22a-uboot-qsdk12-5-build` @ `1bf96c92`（父提交 45c07fbd） | git ls-remote |
| 主线快进到 v28 | **未做**，用户执行（命令见 §4） | — |
| 最近一次成功的固件构建 | run **47287839435**，构建的是 **c82f981e**（不是 45c07fbd；45c07fbd 是这次 run 自动提交的发布提交） | Actions API head_sha |
| 当前可烧录固件 | `artifacts/pa220/builds/latest/u-boot-octeon_pa220.bin`：sha256 `ef321026dafeb1fb…`，1,548,392 B（0x17A068），crc32 `aa504280` | 下载复算 |
| 内容 | v27 圆形进度 + 网页终端 + MAC 管理（不含 v28） | 固件内含字符串 /webterm/exec、/mac/set |
| 设备上实际运行的版本 | **未知**（最后一次确认的是 v26b，crc 050ecafa） | 用户报告 v26b.txt |
| 触发构建 | `gh workflow run pa220-p5-2c-octeon.yml -R sdzbzyh/uboot-qsdk12.5-build --ref <分支>` | 推送不会自动触发：push 触发器只监听 feature/pa220-ubootkit-web |

## 2. 版本谱系（v24 之后）
| 版本 | 提交 | 内容 | CI / 固件 | 设备验证 |
|---|---|---|---|---|
| v24 | d8d8e524 | 修复网页永不写入（plan JSON 少一个 `}` + 面板被 main.js 销毁） | 47077269742 / e62fd546 | 通过（370 块，crc 5b58e78e） |
| v25 | 69f2d1d5 | 真实完成提示、bulk erase、done 幂等回放、network 端点 | 47095841912 / 38d923cb | network 通过；速度未修好 |
| v26 | 3d557c7d | 512 KiB 对齐 staging，速度约 35 MB/s | 47136089174 / aa960d72 | 速度通过；uboot 页未修好 |
| v26b | 4100fd2b | uboot 页 ensureApplyPanel + token 守卫 | 47246377594 / 48af5f65（1,542,184 B） | 通过（crc 050ecafa） |
| v27 | cc366bf2（文档 bdae0f19） | 圆形进度；uboot 页去掉自定义升级功能 | 没有单独构建过 | 未验证 |
| — | c82e78fc | 网页终端 + MAC 管理（WIP 救回） | 47282328535 **失败**（cli-hooks 测试） | — |
| — | c82f981e | 测试桩 cmd_tbl_s 的 usage 字段挪到 cmd 之后 | 47287839435 成功 → 发布提交 45c07fbd / ef321026 | **未验证** |
| v28 | 1bf96c92 | initramfs / ptable / cdt 三个页面及接口 | 未构建；本机 8 组测试通过（用户报告） | 未验证 |

## 3. v28 明细与风险（构建或烧录前必须先处理）
- **initramfs**（`/result` type=initramfs）：校验镜像是 initramfs 后，等响应发完再执行 RAM 引导 `bootoctlinux`。不写任何存储。**风险低。**
- **ptable**（`pa220_web_build_ptable_result`，cmd_pa220_web.c 约 1655 行）：**在 `/result` 当场把整个上传文件从 eMMC LBA 0 开始写入**。没有确认令牌，没有回读校验。唯一的检查是“能解析成分区表、且不超过 eMMC 容量”。**如果上传的是大镜像，会覆盖 part1/part2（出厂回滚通道）。** 建议：限制写入长度（MBR 1 扇区 / GPT 主表 34 扇区），要求 part2 表项与现状一致，改成 plan/apply 带令牌的流程，并加回读校验。
- **cdt**（约 1717 行）：把上传的 DTB 写到 SPI `0x400000`。没有令牌，没有回读校验，超过 64 KiB 的部分会被悄悄截掉，写完自动重启。设备 SPI 备份里 `0x400000` 起 64 KiB 全是 0xFF，所以不会破坏现有数据，**但 PA-220 上没有任何代码会读这个位置**（CDT 是高通 IPQ 平台的概念）。这个功能实际上没有作用。建议删除，或者改为只读展示。
- 修改前请用户先决定：ptable / cdt 是加固、禁用还是删除。

## 4. 下一步
- **用户（同步主线）**：在 v28 风险处理完之前不要快进。处理完后执行：
  `gh api -X PATCH repos/sdzbzyh/uboot-qsdk12.5-build/git/refs/heads/arena/c9552be4-uboot-qsdk12-5-build -f sha=<v28 修正后的提交> -F force=false`
- **用户（设备，可以并行）**：复测 ef321026（v27 + 网页终端 + MAC 管理）。烧录后 crc32 应为 aa504280。点 MAC 保存之前先备份 EEPROM TLV。
- **开发会话**：按用户对 §3 的决定修改 ptable / cdt → 跑 CI 的 8 组测试 → 推送本会话分支 → 请用户快进并触发构建。

## 5. 已知的坑（都已发生过）
- main.js 的 `appInit` 会用 `body.innerHTML` 整体重绘页面，静态面板会被销毁。页面逻辑必须能在活的 DOM 里重建面板（参考 firmware.html / uboot.html 的 ensureApplyPanel）。
- 测试要跑 `pa220-p5-2c-octeon.yml` 里的全部 8 组（http-lifecycle、service-sanitized、timewait-sanitized、dhcpd-core、dhcpd-adapter、command-dispatch、cli-hooks、ubootenter），不只是 http_lifecycle 的 run 脚本。改测试桩的结构体会影响其他测试组（c82e78fc 就是这样失败的）。
- 补丁 0018 是多余的：build-pa220.sh 先应用 patches/pa220/*（约 94 行），再直接复制 u-boot/common/cmd_pa220_web.c（约 181 行）覆盖。改后端只改 cmd_pa220_web.c。
- 改了页面资源后要重新生成 pa220_fsdata.c。不同 Python 版本只会导致 gzip 头里的 OS 字节不同，属于正常现象。
- SPI 里 U-Boot 区域是 `0x250000 + 0x180000`（pa220_storage_uboot.c 的 "custom" 行）。但网页升级允许的镜像最大是 2 MiB（pa220_image.c 的 OCTEON_IMAGE_MAX 0x200000），CI 也不检查大小。当前固件还剩约 24 KB。用户决定暂缓处理，这里记录在案。
- 一个会话只能推送自己的 `arena/<id>` 分支。`git push origin HEAD` 会在远端新建同名分支，这是正常的，不是失败。

## 6. 文档中已知的不一致（未修正）
- `AGENTS.md`：指定的主分支是 feature/pa220-ubootkit-web（已过时）；“不要让用户上传文件”与当前的工作方式冲突。
- `doc/pa220/EXECUTION-CONTEXT.md`（停在 11-29）：“不得执行 bootoctlinux”“不得开放命令执行、刷写”与 K8 的实际需求冲突。这些属于历史约束，现在不适用。
- `reports/pa220/HANDOVER.md`：§0 状态表停在 v26；§7.4 和 §10 没有更新（v24 / v26b 的设备验证都已通过）。
- `reports/pa220/K8/IMPLEMENTATION.md` 约 852 行：`71abc2f0` 应为 `cc366bf2`。
