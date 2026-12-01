# K6 设备会话 A 执行清单（RAM-only，2026-11-30）

范围：P5-3 浏览器验收（桌面）+ K4 上传实机验证 + K5 dry-run 实机验证 + 证据回传。
**边界：全程无存储写入、无重启执行；安装执行属会话 B/C 逐项授权。**
按用户 2026-11-30 指示：手机端验收豁免（桌面即可）；P4-7 回归已验收，本轮跳过。

## 前置

1. 镜像：run 46544494831 artifact `pa220-p5-2c-octeon-477f658a…` 内
   `u-boot-octeon_pa220.bin`，**1,506,184 字节**，下载后核对
   sha256 `2d1b9bcf6cbd55751c242c86af31952c214be6a8bde7fe14b4f05cc837f7f68a`。
2. 测试固件：≥64KB 的 ELF / uImage / OCTEON 格式（用 P7-3 dry-run 用过的即可）。
   只进 RAM，不会被写入。
3. PC 与设备同段（直连/交换机），串口控制台照旧；TFTP server 备好。
4. 设备 IP = 之前会话用的地址。

## 步骤 1：触发 + 加载 + 启动（同 P9-1 流程）

- 上电，串口触发恢复模式（工具或串口键序，同上次）。
- TFTP 加载 RAM test BIN 到 loadaddr 并启动。
- Web 服务就绪标志：串口出现 `bounded read-only HTTP service on TCP port 80`
  （如需手动启动：`pa220 web`）。
- **[E0] 串口日志**：从触发到服务就绪导出/保存完整会话文本。

## 步骤 2：浏览器逐页验收（P5-3，桌面）

浏览器访问 `http://<设备IP>/`，逐项勾选：

- [ ] 首页 sysinfo 卡片正常，侧边栏导航出现（风格与 uBootKit 同款）
- [ ] network 页打开正常　　　**[E1] 截图**
- [ ] env 页打开正常　　　　　**[E2] 截图**
- [ ] syslog 页打开正常　　　 **[E3] 截图**
- [ ] settings 页打开正常　　 **[E4] 截图**

## 步骤 3：K4 上传实机验证

- [ ] firmware 页：选择测试固件 → 上传 → 显示**上传成功**（文件名/大小/类型）　**[E5] 截图**
- [ ] （可选）F12 → Network → POST /upload → Response 为 `{"status":"success",...}`

## 步骤 4：/api/storage 真机盘点（K5）

- [ ] 浏览器地址栏 `http://<设备IP>/api/storage` → JSON 正常返回　**[E6] 复制 JSON 存 txt**
- 预期（P7-3A 实况数）：`"capacity_sectors":57802752`；**7 个分区条目**
  （index 1/2/3/5/6/7/8；index 4 为 MBR 扩展容器，扫描器不列出；
  type 0x83/0x82，start_lba 16/3968/8004032/16004112/40004176/48004240/48008208，
  PRIMARY/LOGICAL 与 P7-3A 一致）。
- env 页**不存在是设计行为**（D-033/K3 裁剪：env 写类入口不开放，导航无此项）。

## 步骤 5：/result dry-run 实机验证（K5，plan-only）

- [ ] 回 firmware 页，点 **Update**（continue 按钮）→ 显示成功信息（"仍处于
      U-Boot Web 恢复模式…"类文案）　**[E7] 页面截图**
- [ ] F12 → Network → POST /result → Response JSON　**[E8] 复制/截图**
- 预期：`"status":"success"`、`"target_partition":2`、`"reboot":false`、
  含 required_sectors/repartition 等计划字段。
- [ ] 串口扫一眼：**无**任何 mmc write/erase 字样（plan-only 证明）。

## 步骤 6：404 / 405 快检

- [ ] `http://<设备IP>/notexist.html` → 404 页　**[E9] 截图（可与 E1 合并）**
- [ ] `http://<设备IP>/result`（GET）→ 405 Method Not Allowed
- （POST /api/storage 的 405 无法用浏览器直测，Host 已覆盖，跳过）
- 注：404 响应带 HTTP 404 状态行（cmd_pa220_web.c 资产 404 分支）；
  浏览器页面上只见 404 页内容，状态行由 Host 回归与代码路径背书。

## 证据回传

把以下文件直接拖进对话即可（命名随意，我来归档）：

| 模板名 | 内容 |
|---|---|
| `k6-serial-session.txt` | [E0] 串口完整会话 |
| `k6-desktop-network.png` … | [E1..E4] 四页截图 |
| `k6-upload-success.png` | [E5] |
| `k6-storage.json` | [E6] |
| `k6-result-page.png` | [E7] |
| `k6-result-response.json`（或 .png） | [E8] |
| `k6-404-405.png` | [E9]（可选） |

PCAP 可选，不需要专门抓包。

## 会话后

我方收尾：证据归档 `reports/pa220/K6/evidence/`、写 K6 IMPLEMENTATION.md、
更新 COMPLETION-PLAN（K6 状态）、必要时再触发 Actions 记录构建证据。
