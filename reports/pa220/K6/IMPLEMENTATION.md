# K6 实施记录：设备会话 A（P5-3 浏览器验收 + K4/K5 实机验证）

日期：2026-12-01（会话执行 2026-11-30/12-01）。范围：RAM-only，无存储写入、无重启执行。
镜像：run 46544494831（477f658a）RAM test BIN，sha256
`2d1b9bcf6cbd55751c242c86af31952c214be6a8bde7fe14b4f05cc837f7f68a`，1,506,184 字节。
设备 IP 192.168.1.1（RAM-only DHCP pool .100-.107）。

## 验收结果

| 项 | 证据 | 结论 |
|---|---|---|
| P9-1 触发（UBOOT:ABORT→窗口关闭→DHCP/服务就绪） | k6-serial-snippet.txt（转录片段；完整日志 [E0] 待补） | PASS |
| network 页渲染（uBootKit 同款壳/主题/i18n） | E1.PNG | PASS |
| 404 页（未知 URI → 404 页资产；HTTP 404 状态行由 Host 回归+cmd_pa220_web.c 资产 404 分支背书） | E2.PNG、E9.PNG | PASS |
| syslog 页 + 请求环形日志实况（/version /sysinfo POST /upload 等逐条可见） | E3.PNG | PASS |
| settings 页（语言/主题） | E4.PNG | PASS |
| **K4 实机：48,394,104B 真实 PAN-OS initramfs 内核 multipart 上传成功、识别 ELF** | E5.PNG | PASS |
| **K5 实机：POST /result dry-run 成功，continue 契约渲染（"刷写完成/设备已成功更新" + "仍处于 U-Boot Web 恢复模式…"提示）** | E7.PNG | PASS |
| **K5 实机：GET /api/storage 与 P7-3A 实况逐字段一致**（capacity 57802752、DOS/MBR、7 条目 0x83/0x82、start_lba 全同；index 4 为 MBR 扩展容器不列出） | k6-storage.json | PASS |
| 405 门：浏览器 GET /result → 405 method not allowed | result.PNG | PASS |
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

## 待补项（不阻塞 K6 主验收）

- [E0] 完整串口会话日志（触发→TFTP→启动→上传→dry-run 全程导出）。
- [E8] POST /result 响应 JSON（可用 `curl -F "auto_reboot=false" http://192.168.1.1/result`
  复取——plan-only、无副作用；需设备仍在本会话）。

## 状态

K6 会话 A 主体验收完成（10/12 PASS，2 项待补证据）；待 E0/E8 回填后收尾
（COMPLETION-PLAN K6 状态更新）。会话 B/C（SPI 写入、eMMC 安装执行）仍按
逐项授权推进，不在本会话范围。
