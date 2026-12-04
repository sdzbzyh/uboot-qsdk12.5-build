# K6 实施记录：设备会话 A（P5-3 浏览器验收 + K4/K5 实机验证）

日期：2026-12-01（会话执行 2026-11-30/12-01）。范围：RAM-only，无存储写入、无重启执行。
镜像：run 46544494831（477f658a）RAM test BIN，sha256
`2d1b9bcf6cbd55751c242c86af31952c214be6a8bde7fe14b4f05cc837f7f68a`，1,506,184 字节。
设备 IP 192.168.1.1（RAM-only DHCP pool .100-.107）。

## 验收结果

| 项 | 证据 | 结论 |
|---|---|---|
| P9-1 触发（UBOOT:ABORT→窗口关闭→DHCP/服务就绪） | k6-serial-snippet.txt（[E0] 完整日志，用户 2026-12-01 确认无更多内容） | PASS |
| network 页渲染（uBootKit 同款壳/主题/i18n） | E1.PNG | PASS |
| 404 页（未知 URI → 404 页资产；HTTP 404 状态行由 Host 回归+cmd_pa220_web.c 资产 404 分支背书） | E2.PNG、E9.PNG | PASS |
| syslog 页 + 请求环形日志实况（/version /sysinfo POST /upload 等逐条可见） | E3.PNG | PASS |
| settings 页（语言/主题） | E4.PNG | PASS |
| **K4 实机：48,394,104B 真实 PAN-OS initramfs 内核 multipart 上传成功、识别 ELF** | E5.PNG | PASS |
| **K5 实机：POST /result dry-run 成功，continue 契约渲染（"刷写完成/设备已成功更新" + "仍处于 U-Boot Web 恢复模式…"提示）** | E7.PNG | PASS |
| **K5 实机：GET /api/storage 与 P7-3A 实况逐字段一致**（capacity 57802752、DOS/MBR、7 条目 0x83/0x82、start_lba 全同；index 4 为 MBR 扩展容器不列出） | k6-storage.json | PASS |
| 405 门：浏览器 GET /result → 405 method not allowed | result.PNG | PASS |
| **K5 实机：POST /result dry-run 响应逐字段核验**（required_sectors=⌈48394104/512⌉=94520；target #2 3968/8000064 容量充足；reboot:false；repartition:null；board_compatible=0/crc_valid=0 为 ELF 诚实披露） | k6-result-response.txt（[E8]） | PASS |
| **install slot 跨连接持久实机验证**（curl 新连接消费浏览器会话上传） | k6-result-response.txt（[E8]） | PASS |
| P4-7 回归 | 用户 2026-11-30 已验收 | 跳过（用户指示） |
| 移动端验收 | 用户指示豁免 | 豁免（用户指示） |

## 设计说明（对用户问题的澄清）

- **env 页不存在是设计行为**：K3 按 D-033 裁剪——env set/unset/reset 属写类入口，
  不开放（导航亦无此项）。页面集合 = sysinfo/network/syslog/settings/404 + firmware。
- **405 门**：GET /result 返回 405（Allow: POST），POST /api/storage 返回 405（Allow: GET）；
  前者已实机验证，后者由 Host 回归覆盖。

## 边界确认

- 会话全程无任何存储写入/擦除/重启执行（串口片段无写入字样；完整日志 [E0] 待补传）。
- dry-run 为 plan-only：/result 只产出安装计划 JSON，恒 reboot:false。

## 待补项（已全部回填，2026-12-01）

- [E0] 完整串口会话日志：用户确认既有转录即完整内容（k6-serial-snippet.txt）。
- [E8] POST /result 响应：curl 复取成功（k6-result-response.txt）。

## 状态

**K6 完成（2026-12-01）**：12/12 项 PASS，证据齐备（截图 8 张 + 转录 3 件）。
构建证据沿用 run 46544494831（477f658a；此后提交均为文档/证据，未改代码）。
移动端豁免、P4-7 跳过均按用户指示记录。会话 B/C（SPI 写入、eMMC 安装执行）
仍按逐项授权推进，不在本会话范围。
