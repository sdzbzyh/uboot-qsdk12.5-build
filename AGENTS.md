# Repository Agent Instructions（2026-12-04 重写，取代旧版）

本文件是本仓库唯一现行的 AI 会话规则。`doc/`、`reports/` 下的其他文档都是**历史资料**，其中的“不得 / 必须 / 禁止”只对当时的阶段有效，不再自动生效；仍然有效的规则已收录在本文件中。

## 入口
1. 先读本文件，再读 `reports/pa220/K8/` 下最新的 RESUME 接续文档（扩展名 md），按其中的优先级执行。
2. 需要背景时，按需检索 HANDOVER / IMPLEMENTATION / 历史文档，不要通读。

## 分支与发布
- 主线：`arena/c9552be4-uboot-qsdk12-5-build`。各会话只提交、推送**自己的** `arena/<id>` 分支（`git push origin HEAD` 在远端新建同名分支是正常现象），由用户快进同步到主线。
- 不强制推送；不用 `git reset --hard`、`git clean -fd`；不合并 PR #1。
- 只暂存本次改动的文件，不用 `git add -A`。
- 推送后用 `git ls-remote` 确认远端等于本地 HEAD。本地提交不等于已发布。
- 固件构建：`gh workflow run pa220-p5-2c-octeon.yml -R sdzbzyh/uboot-qsdk12.5-build --ref <分支>`。推送不会自动触发构建。CI 成功后会自动把可烧录固件提交回该分支（`artifacts/pa220/builds/latest/`）。

## 防循环
- 需要核实时直接调用工具，最多一次。不要在思考里反复确认“要不要查”。查不到就标“未验证”，继续往下做。
- 同一动作失败 2 次：停止，把原始错误贴给用户，等用户决定。
- 规则之间出现冲突时：不要自行权衡，直接问用户。

## 读取限制
- 超过 200 KB 的文件不整篇读取，只用 grep/head 检索。包括：`*.har`、`*.log`、`*.pcapng`、`*disassembly*`、`PA220-Test/`、`reports/**/evidence/`、`artifacts/`。
- `u-boot/net/pa220_fsdata.c` 是由 `scripts/generate-pa220-fsdata.py` 生成的，不要阅读；看差异只用 `--stat`。
- 给用户的命令里，文件扩展名放进变量（如 `SH=.sh`），避免聊天界面把文件名改写成链接。

## 工程规则（现行）
- 后端只改 `u-boot/common/cmd_pa220_web.c`。构建时它会被直接复制，覆盖补丁结果，因此补丁 0018 是多余的。
  - 例外（用户 2026-12-04 授权，R 阶段读写速度优化）：可以改 `u-boot/include/net/tcp.h`、`u-boot/net/tcp.c`（TCP 核心，`build-pa220.sh` 也会直接复制）和 `u-boot/net/pa220_storage_uboot.c`（SPI 布局表）。改 TCP 核心必须同时补 `tests/host/http_lifecycle/test_http_lifecycle.c` 的单元测试。
- C89/GNU89，GCC 零警告（隐式声明视为错误）。串口插桩每个事件一行，以 `[web]` 为前缀。
- 改页面资源（`assets/pa220-fsdata/`）后必须重新生成 pa220_fsdata.c。
- `main.js` 是 uBootKit 原版前端，除了让侧边栏与原版对齐，不做修改。它的 `appInit` 会用 `body.innerHTML` 重绘页面，页面里的静态面板必须能在活的 DOM 中重建（参考 ensureApplyPanel）。
- 页面脚本：upload 类页面（firmware / uboot / initramfs）由 `apply.js` 包装 FileUploadComponent；备份页的“写回完整 eMMC 镜像”卡片写在 `backup.html` 里（main.js 不重绘备份页），由 `restore.js` 接管（R 阶段，用户 2026-12-05 指定放在备份页、不加侧边栏入口）。新增页面脚本要加进 `scripts/generate-pa220-fsdata.py` 的 ASSET_MAP。不要为了 SPI 窗口精简页面脚本（用户 2026-12-05），窗口不够就扩大擦除窗口。
- 刷写进度一律用 uBootKit 圆形进度（`.bar-circle` + `--percent`），不加线性进度条。
- 推送前跑 `pa220-p5-2c-octeon.yml` 里的全部 8 组测试：http-lifecycle、service-sanitized、timewait-sanitized、dhcpd-core、dhcpd-adapter、command-dispatch、cli-hooks、ubootenter。

## 设备安全（现行）
- 任何持久化写入（eMMC / SPI / EEPROM）都必须走 plan → 确认令牌 → apply → 回读校验，并由用户在页面上明确触发。不得在 `/result` 当场写入。
- eMMC part2（出厂 sysroot，LBA 3968 起）是回滚通道，除非用户在重分区流程中明确选择，否则不得写入。
- SPI 里 U-Boot 区域是 `0x250000 + 0x200000`（v29b 起；用户 2026-12-04 同意扩大，原为 `+0x180000`；`[0x3D0000, 0xE00000)` 在两份 SPI dump 里全为 0xFF，env 在 0xE00000）。写入不得越过这个窗口，后端在 `/result` 和 apply 两处检查（`PA220_WEB_UBOOT_WINDOW`）。
