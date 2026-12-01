# K7.5 执行手册 —— Web 备份端点（SPI 全量/区间 + eMMC 分区只读导出）

状态：**进行中（2026-12-01 启动，云端里程碑；交付于 K8 会话 C 前）**。
需求源：用户 2026-12-01 提问（"备份功能"）+ 既定排期（会话 B 后、K8 前）。
移植参考（同仓）：`u-boot-2016/failsafe/modules/backup.c`（原作者 backup
模块，517 行）+ `doc/pa220/ui-reference/uBootKit-fsdata-*/backup.html`
（原版页面，131 行）。UI 契约：uBootKit 同款（用户四点补充之一）。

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
