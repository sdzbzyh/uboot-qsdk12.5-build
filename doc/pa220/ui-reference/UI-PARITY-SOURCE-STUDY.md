# uBootKit Web UI 同款界面源码研究（2026-11-30）

依据用户 2026-11-30 指示（D-033）：PA-220 Web 界面须与 uBootKit 界面相同；本文记录固定源码研究结论与 PA-220 移植方案。参考文件已存入本目录，SHA-256 见各 `SHA256SUMS`。

注意：参考文件保持上游原始字节（含 CRLF 行尾），因此对 `doc/pa220/ui-reference/` 目录运行 `git diff --check` 报 trailing whitespace 属预期例外；不得为通过空白检查修改这些文件，否则 SHA-256 失配。

## 参考来源

| 仓库 / commit | 内容 | 本地路径 |
| --- | --- | --- |
| `chenxin527/uboot-qsdk12.5-build@9ce315735ac88fd0a7c7697bc527a8616ed0a972` | uBootKit 固定评估基线，GPL-2.0 | `ui-reference/uBootKit-fsdata-9ce315735ac88fd0a7c7697bc527a8616ed0a972/`（12 个 fsdata 文件） |
| `1980490718/u-boot-2016@1f0979a2f6871eeb93e191e1dc9052a222b83919` | 上游 Argon 页面参考 | `ui-reference/upstream-pig-1f0979a2/`（index/style/term/about） |

关键服务端源码（仅研究用，取回 `/tmp/pa220-ui-study/`，未入库）：`failsafe/fs.c`、`failsafe/makefsdata`、`failsafe/failsafe.c`。

## uBootKit 界面架构结论

1. **页面集合**：fsdata 静态页 `index(sysinfo)/network/env/settings/backup/mac/syslog/webterm/reboot/404.html` + `main.js`（283,435 bytes）+ `style.css`（87,355 bytes）；导航另含 `firmware/art/cdt/ptable/simg/uboot/mibib/initramfs` 页面（由服务端模块动态生成或按设备能力启用）。
2. **导航**：`main.js` `getNavigationConfig()` 生成侧边栏，16 项 `path/labelKey/id`；桌面侧边栏 + 移动端 overlay/toggle；页面壳 `<div class="app"><aside id="sidebar">…` 各页一致，`data-page` 驱动激活态。
3. **i18n**：`data-i18n` 属性 + `zh-cn`/`en` 双语。
4. **主题**：CSS 自定义属性（`--bg/--panel/--primary/--nav-*/--terminal-*` 等），深色优先 + 亮色切换。
5. **API 面**：`/sysinfo`、`/version`、`/network/info|set|reset`、`/env/list|set|unset|restore|reset/single|reset/all`、`/mac/info|set`、`/backup`、`/upload`、`/webterm/exec|upload|cmdlist`、`/mibib/reload` 等。
6. **静态资源管线**（`makefsdata`，Perl）：可选 minify（html-minifier-terser / cleancss / terser）→ 文本文件 gzip → 生成 `httpd-fsdata.c`，`struct fs_desc {path,data,size,uncompressed_size,is_gzip,content_type}[]`；`fs.c` 顺序查找。
7. **服务模型**：嵌入文件系统 + gzip（`Content-Encoding: gzip` 语义），非单包单响应；支持大文件多次发送。

## PA-220 移植方案

1. **复用资产**：`style.css`/`main.js`/页面壳按 GPL-2.0 原样移植，保留版权头；页面集合按 PA-220 能力裁剪与新增（见 3）。License 兼容：本项目 U-Boot 为 GPL-2.0+。
2. **服务端升级（前置工程）**：当前 P5-2B/P5-3 响应上限 1460 字节单包，无法承载 87 KB CSS。需实现：多 TCP 分段响应（按 MSS 迭代发送，复用现有 64 槽 TIME_WAIT 管理）、静态文件描述符表（path/gzip data/size/content-type）、`Content-Length` + `Content-Encoding: gzip`。gzip 原样转发不解压（U-Boot 无解压需求），Host 回归覆盖分段发送、满窗、连接复用与主动关闭。
3. **页面映射**（能力对齐，不虚设按钮）：
   - 保留：`sysinfo`（现有只读快照）、`network`（MGT 状态只读 + 服务 start/stop 现有能力）、`syslog`（现有日志）、`404`。
   - 新增（P6）：`upload` 接收/校验页（RAM-only validator gate 后端）。
   - 新增（P8，D-033）：`firmware` 安装页 —— 固件解析/dry-run + 用户选项：是否重新分区、分区大小表、不重分区时安装位置选择；执行前显示 manifest 与确认流程。
   - 暂不提供：`webterm/exec`、`env set/unset/reset`、`mac set`、`reboot`、`backup` 写入类端点（各按独立阶段审查后启用，UI 对应项显示为禁用/未开放，与 uBootKit 视觉一致但不虚设功能）。
4. **构建管线**：移植 `makefsdata` 为仓库脚本（Python，gzip + 元数据，minify 可选），输出补丁生成器可用的 C 数组；纳入 Actions 构建与镜像大小记录。
5. **资源预算**：style.css gzip 后估计 ≈15 KB、main.js ≈60–70 KB（以实际为准）；镜像大小增长在 Actions 构建记录核对；如超预算再裁剪字体/图标。

## 验收补充（并入 P5-3/P8）

- 桌面 + 移动浏览器对比 uBootKit 原版截图：导航/卡片/主题/表格布局一致。
- 所有页面经 `Content-Encoding: gzip` + 多分段加载成功；无未实现的可操作按钮。
- 安装页仅显示当前已验证的后端能力；执行类按钮在对应阶段验收前禁用。
