# P9-1 实机验收证据（会话 A：RAM-only）

本目录存放 uBootEnter 网络中断（P9-1）的实机验收材料。product 镜像以 RAM 方式
加载验证，不改动 SPI flash。验收门见 `reports/pa220/P9-1/IMPLEMENTATION.md`。

## 待上传文件命名

| 文件名 | 内容 |
| --- | --- |
| `p9-1-tool-selftest.txt` | PC 侧自测：`uBootEnterWindows-selftest.py` + 作者工具三阶段通过的输出文本 |
| `p9-1-trigger-serial.txt` | 触发路径全程串口文本（listening → UBOOT:ABORT 回复 → window closed → pa220 web start） |
| `p9-1-tool-output.txt` | 作者工具三阶段输出（复制文本或截图） |
| `p9-1-trigger.pcapng` | Wireshark 抓包，显示过滤 `udp.port in {40508 37541 37540}` |
| `p9-1-notrigger-serial.txt` | 不触发路径：5 秒窗口关闭（no valid request received）后 bootcmd 现象 |
| `p9-1-serialkey-serial.txt` | 串口按键打断路径（与网络触发互不干扰） |

## 日志判读说明（实机串口中属预期的输出）

- `octrgmii0: Down` / `octrgmii0: Up 1000 Mbps Full duplex` 及行内 ` 1 ` / ` 0 `
  数字：监听窗口开始（eth_init 拉链路）与结束（eth_halt 释放）的驱动打印，属预期。
- 到达提示符后自动出现的 `pa220 web: RAM-only DHCP server enabled ...`：P4-7 boot
  policy 在进入 CLI 或 bootcmd 失败后自动启用维护服务；该消息在 TCP 80 监听器
  建立成功之后打印，出现即代表 HTTP 服务已在运行，无需再敲 `pa220 web start`。
- `pa220 web status` 显示 `PA220 maintenance: PAUSED (command active)`：状态命令
  自身执行期间调度器即处于 PAUSED，属预期。
- `**File not found /vmlinux.oct3-mp**` / `## No elf image at address 0x21000000`：
  eMMC 尚未安装内核（内核安装属 P8），bootcmd 尝试失败回到 CLI 属预期。

## PASS 判读（全部满足才算通过）

1. 串口出现 `pa220 ubootenter: listening on MGT octrgmii0 UDP 37541 for UBOOT:ABORT`。
2. 触发后串口出现 `pa220 ubootenter: UBOOT:ABORT from 0.0.0.0; replied UBOOT:ABORTED,
   maintenance address 192.168.1.1`（无 ipaddr env 时）。
3. 串口出现 `pa220 ubootenter: window closed (autoboot aborted by UBOOT:ABORT)`，
   设备停在 CLI 提示符。
4. `pa220 web start` 后工具 `/version` 检测通过（响应以 `U-Boot` 开头），
   浏览器打开维护页面；或手动打开 `http://192.168.1.1/`。
5. pcap 中可见 PC `sport 40508 → dport 37541` 的 `UBOOT:ABORT` 与设备
   `sport 37541 → dport 37540` 的 `UBOOT:ABORTED`。
6. 不触发时 5 秒窗口自动关闭，bootcmd 按配置执行（现象记录即可：加载成功进入
   系统或 ext2load 失败回 CLI 均属预期，取决于 eMMC 内容）。
7. 串口按键打断与网络触发互不干扰。

## 镜像基线（Actions run 46380809142，commit b32ce014）

- product 镜像 `u-boot-octeon_pa220.bin`：1,416,232 字节，
  SHA-256 `9b974925fdfe352445910fb0bc150484fd10273618f18e2f410f99f9eeb3a105`
- RAM-test 镜像：1,413,032 字节，
  SHA-256 `4d43af4de0b3cacac29990d547a0b472f50c70a5a74378e1aed5227d73c49f2f`
- 时间戳内嵌，每次重新构建 SHA 都会变化；以本次 run 的产物为准核对。
