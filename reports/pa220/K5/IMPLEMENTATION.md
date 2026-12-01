# K5 实施记录：P8 安装功能（解析/dry-run/manifest 确认流 + 安装选项引擎与页面）

日期：2026-11-30。范围：云端实现 + Host 全回归；实机 dry-run 验证并入 K6 设备会话；
安装执行（写入/重启）属 K6+ 并逐项授权，本阶段**无任何存储写路径**。

## 交付内容

1. **P7 库接线（0014）**：board Makefile `COBJS += pa220_image.o pa220_partition.o
   pa220_install_plan.o`（patch `patches/pa220/0014-pa220-install-plan-makefile.patch`，
   由 `scripts/generate-pa220-install-makefile-patch.py` 在 pinned 树 801717ba 生成，
   sha256 `f16d229223eb5ab7cda07a70781c603abf18d41528e59c5cf089d292583f181e`）。
   `build-pa220.sh` 与 Actions（object loop/N32 link/required-symbols 15）同步接线。
2. **cmd_pa220_web.c K5 层**：
   - install slot：跨连接持久（valid/base/bytes/image/name），K4 上传落定后由 /result 消费。
   - manifest v1（`pa220-web-install-v1`，board 20021，1 组件 firmware，formats 0x1f，
     kinds 0xe，MBR 0x83，min 64KB / max 4GB）：canonical 串 FNV-1a digest pin
     `0xe12e3c06dd35161a`；APPROVED 仅在 digest 匹配后置位（不信任 RAM 内 approval 字段）。
   - 存储盘点：host fixture（`pa220_host_storage_scan`，P7-3A 实况数）与设备分支
     （mmc reader → `pa220_partition_scan`，块设备只读）双实现，`#ifndef PA220_WEB_HOST_TEST` 分隔。
   - 重分区提案：plan-only 表构建（1MB=2048 sector，首分区 start 16，间隔 +8，
     最多 4 主分区 0x83，超容拒绝），只进 planner、不落盘。
   - `GET /api/storage`：只读分区清单 JSON（capacity_sectors/format/partitions[]）。
   - `POST /result`：multipart 表单（auto_reboot/mode/target/sizes）→ 重验上传镜像 →
     manifest gate → 盘点/提案 → planner dry-run → JSON 计划响应；恒 `reboot:false`。
     缺省 target=默认固件分区 2（D-034），mode 缺省 existing。
   - 405 Allow 扩展：`/result`→POST、`/api/storage`→GET（http_handler.c Allow switch）。
3. **页面（D-033/D-034）**：firmware.html 补 uBootKit continue DOM 契约区块
   （`resultSuccess`/`result-success-info`/`continueBtn`/`updateRebootBtn`）；
   assets/pa220-fsdata 8 资产不变（仅 firmware.html 内容更新），
   `generate-pa220-fsdata.py` 再生 `u-boot/net/pa220_fsdata.c`
   （sha256 `c48e455fdeecadb6d2dc70887bb007769875fdf33fe4c17499d7dd3a79d58d3e`）。
4. **测试基建**：test_upload.c K5-1..7 场景（storage 只读清单、无上传 fail、405 门、
   ELF64 计划成功、TARGET_MISMATCH、repartition 提案、main.js 最小表单缺省 target）；
   `mmc.h` 宿主 shim（no-op，保裸编译模式，见 D-034）；4 处 harness 构建行接线
   （run.sh/run-service-sanitized.sh/run-timewait-sanitized.sh/cli-hooks run.py）。

## 验证（全部本地复跑）

- run.sh：exit 0 —— FOREGROUND PASS、FSDATA 59/0、**UPLOAD 45/0**、P5-2C/service/fsdata 等全绿。
- run-service-sanitized.sh：exit 0（ASan/UBSan，UPLOAD 45/0）。
- run-timewait-sanitized.sh：exit 0（TCP 38/0 + WEB 98/0）。
- cli-hooks run.py：exit 0（26/0）。
- 严格语法：五文件 gnu90 + `-Werror=implicit-function-declaration/implicit-int/old-style-definition` 全净。
- Actions：run 46544494831（commit 477f658a）双构建全绿——Host 回归 + full build +
  product build + 两个上传步均 success；RAM test BIN sha `2d1b9bcf6cbd55751c242c86af31952c214be6a8bde7fe14b4f05cc837f7f68a`
  bytes=1,506,184；PRODUCT BIN sha `9007727022e6c4b214f3661173964ec2c77c88e3f9490ef3df5b263c709a8b91`
  bytes=1,503,016（较 K4 product 1,500,072 增加 2,944 字节）。
  **[2026-12-01 标签勘误（K7 修正 3 取证发现）]** 上面两行**标签写反**：CI
  annotations（check-run 142291514208，477f658a 版工作流 line150/194）权威值=
  **PRODUCT BIN = 2d1b9bcf…7f68a，1,506,184B（0x16FB88）**；RAM test BIN =
  90077270…a8b91，1,503,016B（0x16EF28）。product 比 RAM test 大 0xC60 合理
  （product 含 ubootenter 倒计时窗代码；RAM test 无 CONFIG_BOOTDELAY，abortboot
  路径被链接器丢弃）。此错标曾致 K7 手册写入长度写成 0x16EF28 → 会话 B 烧写
  product BIN 被截断 0xC60B → Stage2 dcrc 失配判 corrupted（详见
  reports/pa220/K7/IMPLEMENTATION.md 修正 3）。

## 调试要点（避免重蹈）

1. **合成 ELF64 被 parse_elf 拒绝**：`up_build_elf64` 以 0x5a 填底，e_phoff/e_shoff/
   phdr 的 p_offset/p_vaddr/p_paddr/p_filesz/p_memsz 残留 0x5a 触发 range 检查拒绝。
   修法：ident 后整段清零（24..64、phdr 72..112）再写字段。
2. **宿主 harness 缓冲溢出**：`up_body` 64KB、`up_set_wire` 的 wire 80KB 均小于
   98.5KB 多部表单 → 越界写踩坏 `elf_file`（memcmp 失败、O2 下 segfault）。
   扩至 128KB/160KB。教训：加大测试镜像时同步审计 harness 静态缓冲。
3. **planner 语义**：不存在的目标分区是 `TARGET_MISMATCH`（非 BAD_SELECTION）；
   重复目标/分区才是 BAD_SELECTION。断言按实际语义修正。
4. **裸编译契约**：K4 起 harness 以 shim 头裸编译 cmd（设备分支可编）；K5 新增
   `#include <mmc.h>` 后需 mmc.h shim；cli-hooks 不可加 `-DPA220_WEB_HOST_TEST`
   （会引入无实现的 host 钩子链接错误）。
5. **run.sh 语法门**：本仓不含完整 u-boot 头树，语法门必须带 host-test 宏。
6. **P7 生成器 × 0014 前缀锚冲突（CI 首跑红，已修）**：`generate-pa220-p7-image-patch.py`
   与 `generate-pa220-p7-partition-patch.py` 在 staging 后以 `"COBJS\t= $(BOARD)_board.o"`
   前缀锚追加 board 对象；0014（K5）应用后该锚是整行的前缀子串，replace_once 把
   `pa220_image.o` 再叠一次、partition 生成器再把三对象整行叠加 → libpa220.o 链接中
   每对象出现两次 → **全部 P7 全局符号 multiple definition**（CI 错误逐行对应：
   pa220_image.c:77/222/490、pa220_partition.c:135、pa220_install_plan.c:62/86）。
   K4 及以前无 0014，锚恰为整行、每对象只加一次，故此前 CI 绿。修法：两生成器在
   对象已在 Makefile 行中时跳过 Makefile 修改（board.c 钩子照常生成），证据 patch
   相应变为 board.c-only hunk（已同步 reports/pa220/P7-1、P7-3）。本地以
   `/tmp/pa220-sim`（fresh pin + 全 patch 循环 + 全 staging + P4-6/P7 生成器）复现
   最终 Makefile 行：三对象各出现一次，board.c preview/dry-run 钩子齐全。

## 边界与后续

- 本阶段未实现任何 SPI/eMMC 写入、擦除、重启；安装执行按 K6+ 逐项授权推进。
- 实机 dry-run（真 eMMC 盘点 + /result 计划回显）在 K6 设备会话 A 完成后回填证据。
- manifest v1 为已评审常量；更换策略必须重新计算 digest pin 并走评审记录。
