# K3 — uBootKit Web UI 同款移植（fsdata 资产 + 能力映射）

日期：2026-11-30。分支 `arena/c9552be4-uboot-qsdk12-5-build`（自
`feature/pa220-ubootkit-web`）。前置：K2 多分段/gzip 资产框架（u32 头构建
器 + 服务循环体流式发送）。

状态：**实现完成；Host 回归全绿（8 套件）；双构建随 Actions 验证**。

## 移植内容

1. **资产替换（uBootKit 原件，GPL-2.0）**
   - `assets/pa220-fsdata/` 从 K2 占位集（4 文件 1.5KB）换为 uBootKit
     固定基线 `@9ce31573` 的原件。逐字节校验一致（对照 `SHA256SUMS`）：
     `index.html`、`404.html`、`style.css`、`network.html`、`settings.html`、
     `syslog.html`（均 CRLF 原样）+ `main.js`（适配版，见
     `MAIN-JS-ADAPTATION.md`）。
   - gzip 嵌入后：main.js 56,982B、style.css 14,875B、页面 418–912B；
     总计 ~75KB（预算内，预估 60–70KB+15KB 相符）。生成器重跑幂等
     （`PA220_FSDATA_ALREADY_GENERATED=verified`），生成文件
     `u-boot/net/pa220_fsdata.c`（7 表项）已提交。
   - 未嵌入的 uBootKit 页面：`env/mac/backup/reboot/webterm.html`（写类
     端点暂不提供；URL 直达 → 404 资产页）。`firmware/art/cdt/...` 等分区
     页在 uBootKit 中本就由服务端动态生成，PA-220 对应能力后续阶段再议。

2. **main.js 最小适配（5 处，净 -1276B）**
   - 导航裁剪至 PA-220 可支撑页面（overview: sysinfo+syslog；system:
     settings+network）；reboot 项 `getRebootConfig()→null` + 渲染守卫。
   - 完整 unified diff 与理由：`MAIN-JS-ADAPTATION.md`。

3. **uBootKit 形状的服务端端点（http_handler 路由表 +4）**
   - `GET /version`：纯文本 U-Boot banner（保持 K1 记录的 PC 工具阶段 3
     契约：前缀 "U-Boot"）。缺 version 数据 → 500（fail-closed）。
   - `GET /sysinfo`：JSON `{board:{model,ram_size?},uboot_version?,
     cpu:{name,clock_hz}?,mac?,ip?,netmask?}`——与 main.js
     `renderData` 的守卫式 schema 对齐；空缺字段省略不虚设。
     board/版本缺失 → 500。
   - `GET /network/info`：JSON `{ipaddr,netmask,serverip}`（uBootKit 页面
     消费的恰好三键，falsy → 空输入框）。
   - `GET /syslog/poll`：纯文本增量日志（200 空体 = 无新事件；UI 静默）。
   - 写类 URI（env/*/mac/*/network/set|reset/backup/upload/webterm/*/reboot）
     一律不路由：GET → 404 资产页，POST → 文本 404（无 Allow），UI 状态栏
     如实显示 "HTTP 404"。

4. **维护事件环（/syslog/poll 后端）**
   - `http_handler.c` 内静态环 4096B（行上限 128B）：`http_handler_syslog_event()`
     生产、`http_handler_syslog_take()` 单游标增量消费（全设备一游标，匹配
     单浏览器维护场景）；游标落后环窗时从最旧完整字节重同步并前置
     `[log truncated]` 标记。
   - 生产点：cmd_pa220_web 每次请求完成（`METHOD URI -> STATUS`，轮询
     `/syslog/poll` 自身豁免，防自指回声）、TCP listener 就绪、RAM DHCP
     server 启用。
   - 不新增 .c 文件 → Makefile（0013 补丁）、workflow 符号计数、全部
     harness 源清单零改动。

5. **设备信息 getter 扩展（http_handler_uboot.c）**
   - `struct http_handler_info` 增 `version[128]`/`netmask[4]`/
     `server_ip[4]` + flags `0x10/0x20/0x40`。
   - version 取自 `version_string`（extern 声明，宿主 fixture/stub 各自定义；
     设备侧链接 common/version.c）；netmask 取 `NetOurSubnetMask`；
     serverip = 设备自身（RAM 模式下设备即维护服务器）。
   - 全部真实运行时值，缺失即缺省，不合成。

6. **杂项**
   - `.gitattributes`：`assets/pa220-fsdata/** -text`、
     `doc/pa220/ui-reference/** -text`（保护 CRLF 字节跨机一致性，否则
     生成器 verify 会因换行归一化失败）。
   - `http_handler_build_header` 显式 `(void)head_only`（HEAD 语义即
     通告全长后不发送，参数本就未用；http_handler 套件 -Werror 要求）。

## 验证（本地全绿）

| 套件 | 结果 |
| --- | --- |
| tests/host/http_lifecycle/run.sh | FOREGROUND PASS（含 K3 新轮：main.js 57KB 全字节多段比对 psh≥64、/version、/sysinfo、/network/info、/syslog/poll 增量×2、POST /network/set 404 无 Allow）；FSDATA 56 checks/0 |
| run-service-sanitized.sh | 236 checks, 0 failures |
| run-timewait-sanitized.sh | 38+98 checks, 0 failures |
| pa220-cli-hooks/run.py | 26 checks, 0 failures |
| tests/host/http_handler/run.sh | 153 assertions, 0 failures |
| pa220-ubootenter / dhcpd_core / dhcpd_adapter / command-dispatch | 全过 |
| gnu90 严格语法（-Wdeclaration-after-statement -Werror=implicit-function-declaration） | http_handler.c / http_handler_uboot.c 干净；cmd_pa220_web.c 增量为纯 C90 构造（本地 stdint 环境冲突未跑完，Actions 产品构建为准） |
| 0013 补丁链 | 无 Makefile 变更，0001–0013 重放不受影响 |

测试断言注意点（复现用）：
- 前台 fixture 每轮 service 启动都记一条 "TCP listener ready" → 第二次
  poll 的增量语义断言即"只有本轮 listener 事件、请求日志不重复"。
- K3 资产使单包放得下的假设失效：test_fsdata 的单包检查改用 index.html；
  main.js/style.css 断言"头 ≤192B 且 头+体 >1 MSS"。
- `response_capture` 扩至 186KB、长度改 u32，以容纳 main.js 全响应逐字节
  比对。

## 排障记录

- `pa220_web_log_request` 先于 `pa220_web_request_uri_len` 定义 → GCC14
  implicit-declaration 升级为 error（前向声明修复）。
- test_fsdata `len + a->length <= TX_CAPACITY` 最初只放宽 main.js，仍败于
  style.css（14.9KB）——K3 资产集中 >1 MSS 的是 main.js 与 style.css 两个。
- 事件环首版曾计划放 pa220_weblog.c 新文件，会牵动 Makefile 补丁/
  workflow/harness 链；改为 http_handler.c 内静态环 + 导出 API，零链动。

## K4 入口

- P6 上传页（RAM 接收/校验闭环）：`upload.html` 资产 + `/upload` 路由
  （POST 语义需专项设计——现路由表 GET-only，写方法 fail-closed）；
  main.js 的上传流（pageConfigs.needUpload、flashing/booting 页面映射）
  按需逐步解锁导航项。
- 分区信息若要上 sysinfo 卡片：P7-3 分区扫描 API → `partitions` 字段
  （schema 见 main.js renderPartitions）。
