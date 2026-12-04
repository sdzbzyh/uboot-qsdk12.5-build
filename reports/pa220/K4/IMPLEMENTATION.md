# K4 — P6 上传页 + RAM 接收/校验闭环（HTTP 上传后端 + validator gate）

日期：2026-11-30。分支 `arena/c9552be4-uboot-qsdk12-5-build`。前置：K3 资产
与端点框架。竣工计划定位："TFTP PUT 源范围加固" 延后（审计 F-1~F-8），
**安装改走 HTTP 上传**——本阶段交付其设备端与 UI 前提。

状态：**实现完成；Host 回归全绿（新增 UPLOAD 套件 15 checks + 全量 8 套件
回归）；双构建随 Actions 验证。/result 刷写步骤属 K5，未实现且不虚设。**

## uBootKit 上传契约（源码研究固定）

- `POST /upload`：`multipart/form-data`，单文件字段名 = pageConfigs.formDataKey
  （firmware 页 = `firmware`）；XMLHttpRequest 带 upload.progress。
- 响应 200 + JSON：`{"status":"success","info":{name,size,type}}`
  （buildSuccessMessage 渲染 Name/Size/Type 表）或
  `{"status":"fail","info":{type,message}}`（buildErrorMessage 按
  info.type 分派：part_not_found / file_too_big / …）。
- 后续 `POST /result`（auto_reboot）= 刷写执行，K5/P8 范围。

## 设备端实现

1. **解析器 body 通道（http_request.h/.c）**
   - `HTTP_REQ_BODY_MAX` 0 → 0x04000000（64MB）。带 Content-Length 的请求
     在 header_end 处 COMPLETE；`rx_len - header_end` 为已随头部到达的
     body 字节，由调用方排水。parser 自身不缓冲 body。
   - 无 Content-Length 却带尾随字节：保持 fail-closed
     （HTTP_REQ_ERR_BODY_TOO_LARGE，原语义/原测试不变）。
   - Transfer-Encoding / 重复 CL / CL>64MB：拒绝不变；CL>cap 映射 413。
2. **服务循环排水状态机（cmd_pa220_web.c）**
   - 头部 COMPLETE 且 cl>0 → 选 sink：`POST /upload` + 合法 boundary +
     reserve 成功 → RAM sink；其余（含 GET 带 body、POST 到其他路由）→
     null sink（仅计数排水，保持既有 404/405 语义，连接不 RST）。
   - 排水跨多个 service 调用增量推进；每收到一段即刷新 inactivity
     deadline（10s 不活动超时，非总时长）。超限（>64MB / RAM 预留失败）
     → 真 413（不排水即关闭）；超发（len>remaining）→ 400 fail-closed。
   - CLOSE_WAIT 早到 FIN：上传轮 finish 校验截断（fail JSON）；非上传轮
     保持 400。
3. **RAM sink 与 validator gate**
   - 预留：`loadaddr` env（自带十六进制解析，无 simple_strtoul 依赖），
     缺省 CONFIG_SYS_LOAD_ADDR（octeon_common.h = 0x20000000）；
     上界校验 `base + cl + 16MB margin ≤ bi_memstart + bi_memsize`，
     `base ≥ 0x100000`；cap 64MB。
   - 整体接收后**事后解析** multipart（整 body 已在 RAM）：首 CRLFCRLF 定
     part header 尾（前 2KB 内），`filename="…"` 提取（≤63 字符）；
     尾部 1KB 窗内定位 `\r\n--<boundary>--` 闭界；payload memmove 回基址。
   - 校验闭环：接收数 == Content-Length（防截断）+ multipart 框架完整 +
     size>0 + ELF magic 识别（`0x7f 'E' 'L' 'F'` → type:"elf"，否则
     "raw"）。任一失败 → `{"status":"fail","info":{"type":"part_not_found"…}}`
     ——绝不把部分接收报成成功。
   - 成功响应：`{"status":"success","info":{"name":"<filename>",
     "size":<bytes>,"type":"elf|raw"}}`（与 uBootKit UI 渲染字段一致）。
   - 结果经 `http_handler_info` 新字段（upload_result/upload_image/
     upload_fail_type/upload_bytes/upload_name）进入 /upload 路由的
     JSON 构建器；host 侧经 `-DPA220_WEB_HOST_TEST` + 
     `pa220_host_upload_reserve()` 换成普通缓冲（设备分支自包含编译，
     所有既有 harness 零改动）。
4. **上传页资产（assets/pa220-fsdata/firmware.html，PA-220 原件 GPL-2.0+）**
   - uBootKit 页面壳 + UnifiedUploadManager 全部 DOM 契约 id
     （dropZone/fileInput/uploadBtn/progress/success/error 区）， 
     `appInit('firmware')`。
   - **不含** resultSuccess/continueBtn/updateRebootBtn（刷写步骤 K5 再加
     ——上传成功界面只显示校验结果表，不虚设刷写按钮）。
   - ASSET_MAP 增 `/firmware.html` → fsdata 表 8 项再生（幂等 verify）。
5. **main.js 适配 #2**：恢复 `update` 导航组（仅 firmware 一项；art/cdt/
   ptable/simg/uboot 仍属 K5/P8）。i18n 键（nav.update/nav.firmware/
   firmware.title 等）均为 uBootKit 原表既有键。
6. **杂项**
   - `http_handler_build_header` 的 405 Allow 头按 URI 区分：`/upload` →
     `Allow: POST`，其余 `Allow: GET, HEAD`。
   - `/upload` 路由 POST-only：GET/HEAD → 405+Allow: POST；无排水结果时
     → 500 fail-closed。

## 验证（本地全绿）

| 套件 | 结果 |
| --- | --- |
| tests/host/http_lifecycle/run.sh | 全过，**新增 UPLOAD 套件**：①12KB ELF multipart 多段上传 → success JSON + RAM sink 逐字节比对 ②截断（FIN 早到）→ fail part_not_found ③POST /api/status 带 body → 排水后 405+Allow 语义不变 ④GET /upload → 405+Allow: POST ⑤CL=68MB → 413 不排水 ⑥非 multipart POST /upload → fail part_not_found |
| run-service-sanitized.sh | service 236/0 + **UPLOAD 15/0（ASan+UBSan 全排水路径）** |
| run-timewait-sanitized.sh | 38+98, 0 failures |
| FSDATA | 59 checks/0（8 资产表 + firmware.html 断言） |
| cli-hooks / http_handler / ubootenter / dhcpd×2 / command-dispatch | 全过 |
| gnu90 严格语法 | http_handler.c / http_request.c / http_handler_uboot.c / cmd_pa220_web.c 干净 |

## 排障记录（复现要点）

1. **TCP_CORE_MAX_MSS=536**：注入 >536B payload 的段被 tcp_core_input
   拒绝（`payload_len > TCP_CORE_MAX_MSS` → 重复 ACK），测试段须 ≤536B。
   设备侧真实对端 MSS 协商不变。
2. **FIN 消耗一个序号**：测试脚本 FIN 后的纯 ACK 未 seq+1，被 server 判
   乱序丢弃 → 响应重传死锁。真实客户端栈不存在此问题。
3. **writer_json_string(w,s,max) 的 max 是容量上界**：`n==max` 即 fail；
   传 strlen 恰等 → writer 失败 → build -1 → 400。改传 32/64 上界。
4. 405 Allow 硬编码 "GET, HEAD"：/upload 需 "Allow: POST"（build_header
   按 request->uri 区分，无全局态）。
5. 解析器/body 行为变更后 test_26（无 CL 尾随字节 → BODY_TOO_LARGE）语义
   保持不变，原测试未动。

## K5 入口

- `/result`（POST auto_reboot）+ 刷写引擎：P8 固件解析/dry-run/manifest
  确认流；firmware.html 补 resultSuccess/continueBtn 区块与
  `booting.html`/`flashing.html` 动态页（或资产）。
- 上传落点已是 loadaddr RAM 区：K5 可直接在 0x20000000 之上做解析。
- 分区页（art/cdt/ptable/simg/uboot/mibib/initramfs）与 9008/mibib reload
  流程按 P8 设计逐步开放。
