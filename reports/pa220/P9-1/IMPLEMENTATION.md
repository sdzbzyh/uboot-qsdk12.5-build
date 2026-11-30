# P9-1 实现记录：uBootEnter 兼容的网络中断恢复入口（2026-11-30）

状态：**实现与目标构建完成；实机验收待做**（按竣工计划 K1/K6）。
协议来源：`chenxin527/uBootEnter` `uBootEnter.py`（已逐行核对，`/tmp` 研究副本）。

## 协议（与原工具逐字节兼容）

- 请求：以太网目的 `ff:ff:ff:ff:ff:ff`，IP 源 `0.0.0.0`（PC 未配置地址）、目的 `255.255.255.255`，
  UDP sport `40508` / dport `37541`，payload 恰为 `UBOOT:ABORT`（11 字节），约每 300 ms 重发。
- 回复：UDP dport `37540`，payload 恰为 `UBOOT:ABORTED`（13 字节），广播发送。
  **PC 从回复源 IP 得到设备 HTTP 检查地址**，故回复源 IP 必须等于维护服务地址：
  环境有 `ipaddr` 用之，否则回退 `192.168.1.1`（与 P4-7 服务 fallback 一致，不写环境）。
- PC 收到回复后轮询 `http://<源IP>/version`，响应前缀须为 `U-Boot`；随后打开页面。

## 实现

- `u-boot/net/pa220_ubootenter.c` + `include/net/pa220_ubootenter.h`：监听器模块。
  - 窗口内独占 MGT RX：复用 0010 的 `pa220_octeon_mgt_rx()`（NO_WAIT 单 work、
    仅 octrgmii0、外来 work 释放）；经 `NetReceive` 分发到注册的 UDP handler。
  - 严格匹配：dport=37541 且 payload 长度/字节精确等于 magic；触发后只回一次。
  - 资源借还：`ethact` 环境快照/恢复（过长值 fail-closed）、`eth_halt/init`、
    UDP handler 保存/恢复；窗口结束（触发或到期）一律释放。
  - 失败锁存：MGT 未注册、eth_init 失败、初始化后接口漂移、RX 负值、
    `setenv` 失败——任一即永久停用并完整恢复，不反复重试。
  - 编译门：`CONFIG_PA220_UBOOTENTER`（0011 无条件定义）+ `CONFIG_BOOTDELAY > 0`
    双条件；RAM-test 构建（0008 undef BOOTDELAY）编译为惰性 stub，最终镜像无监听行为。
- `patches/pa220/0011-pa220-ubootenter-hook.patch`（生成器
  `scripts/generate-pa220-ubootenter-hook-patch.py`，临时 GIT_INDEX_FILE 保证 diff
  只含本补丁 delta）：`common/main.c` abortboot 轮询 hook（10 ms 循环内，串口键优先）+
  `abortboot()` 分发器窗口收尾调用 + `octeon_pa220.h` 监听开关 + `net/Makefile` 对象行。
  pinned 源正逆 apply PASS；RAM/product 两链重放 PASS；重生成字节一致。
- `patches/pa220/0012-pa220-product-autoboot-window.patch`（仅
  `PA220_PRODUCT_BUILD=1` 应用）：恢复 `CONFIG_BOOTDELAY 5`；PREBOOT/UPDATE_TFTP/
  NETCONSOLE 维持 0008 的移除。安全边界不变：触发只取消 autoboot 进入本机维护入口，
  无远程 CLI、无环境写入、无存储写入、仅 MGT。

## 构建与验证

- Host：`tests/host/pa220-ubootenter/run.sh` — 7 场景（core 31 checks + 6 失败路径场景），
  native + ASan/UBSan，全部 0 failures；stub 分支（无 autoboot 窗口）单独编译验证。
- Actions：同一 workflow 新增 product 构建步（`PA220_PRODUCT_BUILD=1`、独立 checkout/输出），
  校验 `auto.conf` 的 `CONFIG_BOOTDELAY=5` 与 `CONFIG_PA220_UBOOTENTER`，确认
  PREBOOT/NETCONSOLE 未回流，最终符号含 `pa220_ubootenter_poll/window_end`。
  RAM-test 构建继续作为当前测试镜像。

## 实机验收门（K6 会话）

1. 上电进入 autoboot 倒计时期间运行 uBootEnter 工具 → 串口出现
   `pa220 ubootenter: ... replied UBOOT:ABORTED`，autoboot 取消，CLI/维护服务启动，
   PC 工具报 `/version` 200 并打开页面。
2. 不触发时 autoboot 在 5 秒后按 bootcmd 正常启动（product 镜像）。
3. 串口按键打断与网络触发互不干扰；非 MGT 接口不发不收。

完成上述三条并记录抓包/串口日志后，P9-1 才可标记实机通过。
