# P3 设计：装机流程中的重分区与目标分区（K9）

> 状态：**r3（2026-12-04）**。Q6 已答复：不保留 p1，恢复出厂靠整盘镜像写回（§8）。
> **P3-1 ~ P3-5 已实现（代码完成，未构建、未上设备）**：后端 `/repart/plan`、`/repart/apply`、`/result` 的 `set_bootcmd` 与尾部擦除修正、`/api/storage` 新字段；模拟器真实 MBR/EBR；firmware 页安装选项。设备测试清单见 §9。
> 用户 2026-12-04 指示：整盘写回放到最后（R 阶段），读写速度优化一并放在 R 阶段；P3 全部完成后先出报告、维护文档，**询问后再构建**。
> r2 → r3 的变化：R3 从 LBA 2048 起整盘重分（含 p1）；去掉“恢复出厂布局”预设和 EBR 读回需求；
> 输出固定为 DOS MBR，GPT 盘只能走 R3（擦掉 GPT 头）；part2 保护改为按实时表判断；新增 §8 整盘写回。
> 用户授权：“P3 你可以酌情编写”，前提是先交付 v28c 的 bin（已交付，见 RESUME）。
> 基线：v28c。凡是没有在设备上验证的都标注“未验证”。

## 0. 需求

用户在装机时可以选择：
1. 是否重新分区；
2. 如何分区（分区数量、大小）；
3. 把系统安装到哪个分区。

用户原话：原作者的刷机流程会自动把 eMMC 重新分成两个区，把系统装在其中一个分区。用户**不想机械地照搬这种方式**，所以才要设计 P3。

约束（RESUME P3 + AGENTS.md）：
- 写入沿用 K8 模式：plan → 页面展示新旧对比 → 确认令牌 → apply → 回读校验。
- 默认保留 part2（LBA 3968 起，回滚通道）。只有在重分区流程里明确勾选“允许覆盖 part2”时才能动它。
- 先写分区表并回读校验，再写系统镜像。目标分区必须完全落在新分区表之内。
- 进度只用圆形进度；页面显示遵循 uBootKit 原版，任何内容都不得出现在原版卡片之外。

## 1. 事实

### 1.1 出厂 eMMC（设备 MBR 读回 + main 分支根目录取证文件，三者一致）

| 分区 | 起 LBA | 扇区数 | 类型 | 出厂内容 |
|---|---|---|---|---|
| p1 | 16 | 3,952 | 主 0x83 | ext2，1.9 MiB（OEM 小分区） |
| p2 | 3,968 | 8,000,064 | 主 0x83 | ext3，PAN-OS sysroot0（回滚通道） |
| p3 | 8,004,032 (0x7A21C0) | 8,000,064 | 主 0x83 | 出厂 PAN-OS sysroot1；**现在存放 web 写入的 OpenWrt initramfs-kernel 原始镜像** |
| p4 | 16,004,096 | 41,798,656 | 扩展 0x05 | 到磁盘末尾 |
| p5 | 16,004,112 | 24,000,048 | 逻辑 0x83 | ext3 11.4 GiB |
| p6 | 40,004,176 | 8,000,048 | 逻辑 0x83 | ext3 3.8 GiB |
| p7 | 48,004,240 | 3,952 | 逻辑 0x82 | swap |
| p8 | 48,008,208 | 9,794,544 | 逻辑 0x83 | ext3 4.7 GiB |

- 容量 57,802,752 扇区。EBR 位于 16004096 / 40004160 / 48004224 / 48008192，逻辑分区数据 = EBR + 16。
- MBR 四个表项原文（设备读回，2026-12-04）：
  ```
  00 01 01 00 83 03 10 3d 10 00 00 00 70 0f 00 00   p1
  00 00 01 3e 83 03 d0 ff 80 0f 00 00 40 12 7a 00   p2
  00 03 d0 ff 83 03 d0 ff c0 21 7a 00 40 12 7a 00   p3
  00 03 d0 ff 05 03 d0 ff 00 34 f4 00 00 cc 7d 02   p4（扩展）
  ```
- 设备现状（用户报告）：没有重新分区。bootcmd 为 `mmc read 0x21000000 0x7A21c0 0x17138 && bootoctlinux 0x21000000 numcores=4 endbootargs mem=0`：从 p3 起点读 94520 扇区进内存，按 initramfs 引导。

### 1.2 原作者方案（sdzbzyh/pa220-openwrt）

- 自研 U-Boot 默认 `bootcmd`：`ext2load mmc 0:1 0x21000000 /vmlinux.oct3-mp || …bak; bootoctlinux 0x21000000 numcores=4 endbootargs`。也就是从 **p1 上的 ext3 文件系统**读内核文件。
- 装机脚本 `pa220-install`：在内存引导的 OpenWrt 里运行，从 TFTP 取 `*-targz-sysupgrade.tar`，用 `sfdisk` **整盘重分区**：p1 = 2048 起 256 MiB ext3（放内核 `/vmlinux.oct3-mp`），p2 = 余下全部 ext4（根文件系统）。然后格式化、解包。PAN-OS 和全部分区都会被清掉。
- 安装后的内核**写死了根分区**：`CMDLINE := -root=/dev/mmcblk0p2 rootfstype=ext4 …`。以 `-` 开头表示用这串参数替换 U-Boot 传来的全部参数（补丁 958 的注释证实了这一点），所以 **U-Boot 改不了 root**。
- sysupgrade 要求分区布局必须正好是“p2 存在且没有 p3”，否则拒绝升级。

**对 P3 的含义：**
1. 原作者的**持久化安装**（ext4 根文件系统，配置重启不丢）硬性依赖“p1 boot + p2 root，没有 p3”。这和“保留 part2”根本冲突，而且需要 mkfs 和解包 tar.gz，U-Boot 里做不到。如果用户以后想要这种安装，正确的路径是：网页“加载 Initramfs”→ 在内存系统里运行 `pa220-install`。P3 不去重复实现它。
2. P3 做的是原作者方案没有提供的灵活方式：**原始镜像写入到用户选择的分区 + 用 `mmc read` 按 LBA 引导**（即用户现在的做法），再加上可选的、受保护的重分区。
3. initramfs 系统运行在内存里，配置默认重启丢失。若要持久化配置，需要 OpenWrt 一侧把某个分区用作 overlay / extroot（OpenWrt 范畴，不在 U-Boot P3 里）。P3 能做的是**留出并标好这个分区**（见 §2.2 的“数据分区”）。

### 1.3 已在 v28c 中修掉的两个隐患（P3-0，已完成）

- 手工 POST `/result` 带 `target=2`，会武装写入 LBA 3968。现在凡是与 [3968, 8004032) 重叠的目标都会被拒绝。
- v24 的 `mode=repartition`：按一张从未写入磁盘的拟议分区表武装写入（例如 LBA 204824，在 part2 内）。整个分支已删除。
- 另修：`/api/storage` 一直是非法 JSON（结尾 `]}]`）。P3 的目标分区下拉框要用它。

### 1.4 已有可复用代码

- `pa220_partition_scan()`：完整解析 MBR + EBR 链（拒绝重叠、环路、越界），以及 GPT。
- `pa220_install_plan_build()`：在一张分区表上做镜像 → 分区的规划（允许 PRIMARY / LOGICAL，类型 0x83，镜像 64 KiB–4 GiB）。
- eMMC 写入器 `/mmc/plan` + `/mmc/apply`：令牌、512 KiB 分块、每块回读、整体 CRC。按 1024 扇区 erase group 擦除；起点不对齐时会先保存 group 头部，写完再写回（设备验证过：p3 起点前 448 扇区）。

## 2. 方案

### 2.1 流程（firmware 页，同一张原版上传卡片）

**已实现（r3 实际流程）：**
```
选择文件 → 上传（原版）
  └─ #uploadSuccess（原版：文件信息 + 提示 + 更新 / 更新并重启）
       apply.js 在文件信息和提示之间插入「安装选项」（id=pa220Install，卡片内）：
         · 安装到分区 [下拉]（GET /api/storage；只列 0x83；放不下、受保护的显示为禁用）
         · ☑ 写入后把 bootcmd 指向该分区（下面实时显示将写入的命令；非 ELF 镜像自动禁用）
         · [重新分区…] 展开：范围下拉（R1/R2/R3）+ 可用空间、分区行（大小 MiB / 类型 / 删除，最多 8 行）、
           R3 时显示“允许覆盖 part2”勾选、[添加分区] [预览新分区表]
             ① POST /repart/plan → 卡片内显示「当前分区表」（受影响行标红）+「新分区表」+ 受影响列表
                + GPT 提示 + 令牌 + ☐“我已备份，确认使用新分区表” + [写入分区表]（勾选后可点）[取消]
             ② [写入分区表]：R3 再弹一次 confirm；POST /repart/apply（令牌）→ 成功后重新拉取 /api/storage，
                目标自动切到重分区范围内第一个 0x83 分区，状态行显示“已写入并校验通过，目标已设为 pN”
点原版「更新」/「更新并重启」
  → POST /result（原版字段 auto_reboot + apply.js 追加 target、set_bootcmd）
  → GET /mmc/plan → POST /mmc/apply × N（原版圆形进度）
  → 原版完成态；不重启时在原版结果卡里追加一行 bootcmd 结果（saved / failed / skipped）
```

- main.js 不改：apply.js 包装 `showSuccess`（渲染安装选项）和 `continue`（记下要追加的字段），并在 `XMLHttpRequest.prototype.send` 上只对 `/result` 的 FormData 追加这两个字段。新文案写进 `I18N.en` / `I18N['zh-cn']`（只补不存在的键）。
- 重新分区和写镜像是两个独立步骤：分区表写完后用户仍可改目标，再点原版按钮。没点「写入分区表」就点更新，等于不重新分区。

### 2.2 分区规则

**永远不动：**
- LBA 0 的引导代码区（字节 0–445）和磁盘签名：只改 446–509 的四个表项（读 → 改 → 写）。
- r3：p1 不再强制保留（Q6 用户答复）。R1 / R2 保留 p1，R3 覆盖它。

**可重新划分的区域（三选一，页面单选）：**

| 选项 | 区域 | 保留 | 典型用途 |
|---|---|---|---|
| R1（默认） | p3 之后（16,004,096 起） | p1、p2、**p3 和其中的 OpenWrt** | 只重划扩展区，例如合并 p5–p8 成一个大数据分区 |
| R2 | p2 之后（8,004,032 起） | p1、p2 | p3 起点固定为 8,004,032，可改大小；只要新 p3 不小于现有镜像，现在的 bootcmd 仍然有效 |
| R3 | **整盘，LBA 2048 起**（r3），**需 `allow_p2=1`（页面勾选“允许覆盖 part2”并二次确认）** | 无（只保留 LBA 0 引导代码区） | 放弃 PAN-OS 回滚通道，获得整盘空间；GPT 盘转成 MBR |

**新分区：**
- 数量 1–8，大小以 MiB 为单位，最后一个可选“剩余全部”。
- 编号（已实现）：剩余主分区槽位够用时全部做主分区；不够时最后一个槽位做扩展分区 0x05，其余放进去做逻辑分区 p5、p6……。即 R1：全部是逻辑分区；R2：1 个 → p3，2 个 → p3+p4，≥3 个 → p3 + 逻辑；R3：≤4 个全主分区，否则 p1–p3 + 逻辑。
- 起点（已实现）：区域内第一个分区（或扩展分区）紧接保留区开始——R1 = 16,004,096，R2 = 8,004,032（与出厂一致，现有 bootcmd 不受影响），R3 = 2048。之后每个分区和 EBR 起点按 2048 扇区（1 MiB）向上对齐，逻辑分区数据从 EBR 之后下一个 1 MiB 边界开始。最小分区 1 MiB。
- 规划器检查：镜像擦除范围向上取整到 1024 扇区之后，尾部必须仍在目标分区内（现有写入器只保护头部）。这个检查对未重分区的情况同样生效。
- 类型（已实现）：`types` 只接受 83 / 82，缺省全部 83；扩展分区 0x05。不设引导标志（和出厂一致）。CHS 字段写 LBA 模式标记（FE FF FF）。
- 保留的主分区表项按字节原样复制；LBA 0 的 0–445 字节（引导代码 + 磁盘签名）原样保留。
- 预设：r3 删除“恢复出厂布局”（改用 §8 整盘写回）。“合并扩展区”= R1 + `sizes=0`，由页面提供。

### 2.3 目标分区规则

- （已实现）下拉框列出实时分区表里类型为 0x83 的分区，显示编号和大小，下方提示起点 LBA、大小、镜像所需大小；放不下镜像的、和受保护 part2 重叠的显示为禁用。表读不出来（GPT 损坏、空盘）时下拉框禁用并提示先重新分区。
- 默认：p3（可用时），否则第一个可用分区；重分区后自动切到重分区范围内第一个 0x83 分区。
- part2 保护（r3，已实现）：`/result` 的目标与 [3968, 8004032) 重叠时，只要**实时分区表里还有起点为 3968 的分区**（出厂回滚槽）就拒绝；表读不出来也拒绝。R3 提交后该分区不存在，这段扇区属于新布局，重启后依然有效（r2 的会话标志方案已放弃）。
- 写入前必须在**重新扫描的实时分区表**里找到目标分区（不是拟议表）。

### 2.4 开机启动（bootcmd）

- （已实现）勾选时 `/result` 带 `set_bootcmd=true`（默认勾选）。最后一块校验通过后、自动重启之前，后端执行 `setenv bootcmd 'mmc read 0x21000000 0x<起点> 0x<镜像扇区数> && bootoctlinux 0x21000000 numcores=4 endbootargs mem=0'`，然后 `saveenv`，`getenv` 读回比对，串口输出 `[web] bootcmd -> …`。对 p3 + 当前 OpenWrt 镜像生成的正是用户现在手工设置的 `mmc read 0x21000000 0x7a21c0 0x17138 && …`。
- 只对 ELF32 / ELF64 镜像执行（bootoctlinux 只能启动 ELF）；uImage / FIT 返回 `skipped`，bootcmd 不变。
- 失败只算警告（镜像已写好）：最后一块的响应和重放响应带 `bootcmd_state`（`none` / `saved` / `failed` / `skipped`）和 `bootcmd`；页面在结果卡里显示，失败时提示去环境变量页手动设置。

## 3. 后端接口（全部在 `cmd_pa220_web.c`）

### `POST /repart/plan`

**已实现。** 字段：`region`（`1` / `2` / `3`）、`sizes`（十进制 MiB 列表，1–8 项，`0` 表示剩余全部，只能放在最后）、`types`（可选，十六进制，每项 83 或 82）、`allow_p2`（R3 必须为 `1`）。

返回 `info`：`region`、`capacity_sectors`、`format`（当前表：`DOS/MBR` / `GPT` / `none` / `unreadable`）、`current`、`proposed`（`[{index,kind,type,start_lba,sectors}]`，含保留分区）、`affected`（不再原样存在的当前分区编号）、`writes`（`[{lba,what:"mbr"|"ebr"}]`）、`gpt_wipe`、`min_target_sectors`（RAM 中已上传镜像的扇区数，没有则 0）、`confirm: "REPART-%08x"`（对 MBR、各 EBR 内容 + LBA、gpt_wipe、region 取 CRC32）。

`proposed` 不是推算出来的：规划器把要写的扇区叠加在实时盘上，用 `pa220_partition_scan` 解析，解析结果就是 `proposed`，分区数必须与请求一致。R1 / R2 要求当前表是可读的 DOS MBR，否则拒绝。失败统一 `invalid_layout`（附原因）或 `storage_unavailable`。不写盘。

### `POST /repart/apply`

字段：`confirm`。

**已实现。**
1. 令牌必须等于当前计划；重新扫描实时表和容量，必须与做计划时一致。计划一次性：校验通过后立即作废，失败也要重新 plan。
2. 写入顺序：EBR 链从后往前写，**然后写 LBA 0**（提交点：在此之前旧表仍然有效），R3 且 `gpt_wipe=1` 时再把 LBA 1–33 和最后 33 个扇区清零。
3. 每个扇区都读回逐字节比对；全部写完后重新扫描，必须与 `proposed` 完全一致。
4. 撤销已武装的 eMMC 写入计划（旧 LBA 已失效）。
5. 同一令牌重放（完成响应丢失）：只重新扫描比对，返回 `replay:1`，不再写盘。
6. 串口：`[web] repart: ebr lba=… ok`、`[web] repart: mbr committed`、`[web] repart: gpt headers wiped`、`[web] repart: table verified (N partitions)`。

失败（`kind:"repart"`）：`not_planned`、`confirm_mismatch`、`table_changed`、`write_failed`、`verify_failed`，消息里写明旧表是否仍有效。

### `/result`

（已实现）part2 规则按 §2.3 用实时表判断；新增字段 `set_bootcmd`（`true` / `1`）；响应的 `install` 里新增 `set_bootcmd`、`bootable`，其余不变。

**尾部擦除修正（P3-3，已实现）：** 卡片按整个 erase group（1024 扇区）擦除。以前擦除范围的终点没对齐，卡片会一直擦到下一个 group 边界——镜像几乎占满目标分区时就会擦掉下一个分区开头最多 1023 个扇区。现在擦除终点向下对齐到镜像内最后一个 group 边界，末尾不足一个 group 的部分直接覆盖写入；镜像内没有完整 group 时不擦除。起点方向的头部保存/写回逻辑不变。

### `GET /api/storage`

（已实现）新增 `p2_protected`（实时表里还有起点 3968 的出厂回滚分区）、`image_sectors`（RAM 中已上传镜像所需扇区数，没有则 0）、`image_bootable`（ELF 为 1）。

## 4. 页面状态（卡片内）

| 状态 | 显示 |
|---|---|
| 已上传 | 原版文件信息 +「安装选项」（目标、bootcmd、[重新分区…]）+ 原版提示和两个按钮 |
| 展开重新分区 | 范围下拉（R1 / R2 / R3）+ 可用空间、分区行（大小 / 类型，可增删）、R3 的红色“允许覆盖 part2”勾选 |
| 确认分区表 | 当前表（受影响行标红）+ 新表，“以下分区上的数据将不可访问：…”，GPT 提示，令牌，“我已备份”勾选，[写入分区表] [取消] |
| 写分区表 | 状态行“处理中…”（只写几个扇区，瞬间完成），成功后目标自动切换 |
| 写镜像 | 原版圆形进度 |
| 完成 / 失败 | 原版完成态 / `#errorArea`，附 bootcmd 结果 |

取消、失败、刷新都不会留下半个流程：计划只在 RAM 里，没有令牌不写。

## 5. 风险与恢复

| 风险 | 对策 |
|---|---|
| 分区表写坏 | U-Boot 在 SPI，web 恢复照样能进；plan 响应里带旧表（页面提供下载）；最终手段是 §8 整盘写回 |
| 改表后旧数据不可访问 | 只改表项、不擦数据；确认页列出受影响分区；恢复原表后数据还在（被新镜像覆盖的部分除外） |
| part2 被误写 | 实时表判断的拒绝规则 + R3 需 `allow_p2=1` 且页面二次确认；`test_repart` 断言 R1 只写 2 个 EBR + LBA 0 |
| 擦除尾部越界 | 1 MiB 对齐 + 规划器检查 |
| bootcmd 写错 | 只在镜像校验通过后才写；bootdelay 期间可进控制台；env 页可改 |

## 6. 实施分步（每步一个里程碑，跑全部 8 组测试后推送）

| 步骤 | 内容 | 测试 |
|---|---|---|
| ~~P3-0~~ | part2 目标保护、删除 v24 repartition 分支、`/api/storage` JSON | **v28c 已完成** |
| ~~P3-1~~ | 区域 + 布局 → MBR + EBR 扇区，叠加回读做往返验证 | **已完成**（与 P3-2 合并） |
| ~~P3-2~~ | `/repart/plan`、`/repart/apply` | **已完成**：`tests/host/http_lifecycle/test_repart.c`（75 项：出厂表解析、非法输入、R1/R2/R3、3 主 + 3 逻辑、令牌错误、表被改、重放、GPT 拒绝与转换、EBR 写失败旧表不变、引导代码区不变）；设备：未验证 |
| ~~P3-3~~ | `/result`：尾部擦除修正 + `set_bootcmd`；`/api/storage` 新字段 | **已完成**：`test_emmc.c`（77 项：尾部 group 不再被擦、无完整 group 不擦、bootcmd saved 且命令正确、无勾选时不改）；`test_repart.c` 增至 78 项 |
| ~~P3-4~~ | 模拟器：稀疏 eMMC 上写真实出厂 MBR + 4 个 EBR，`pa220_host_storage_scan` 调用真实 `pa220_partition_scan`；模拟卡片的 group 擦除 | **已完成**；`EMU_BUILD_ONLY=1` 只构建 |
| ~~P3-5~~ | 页面（apply.js） | **已完成**：`tests/host/web-emu/audit/repart.js`——英文 R1（1024 MiB + 剩余）和中文 R3（6 个分区：3 主 + 3 逻辑）完整流程：上传 → 预览 → 写分区表 → 目标自动切换 → 更新 → 完成态显示 bootcmd；无页面错误，卡片外无元素；U-Boot、Initramfs、firmware 默认流程回归通过 |
| ~~P3-6~~ | 文档 + 构建 + 设备测试清单（§9） | **已构建**（用户同意）：CI 47459398249，bin sha256 `df548e47…`，1,561,576 B，stage2 五门全过；设备：未验证 |
| R-1..R-4 | 整盘写回，见 §8 | |

## 7. 用户答复与剩余问题

| # | r1 问题 | 状态 |
|---|---|---|
| Q1 | 页面放在哪里 | 用户授权酌情决定 → **firmware 卡片内**（不改 main.js） |
| Q2 | 分区方案 | 酌情 → §2.2（加入 R1 / R2 / R3 三个区域，默认 R1：不动 p1–p3） |
| Q3 | 自动设置 bootcmd | 酌情 → 默认勾选，命令格式与用户现在手工设置的相同 |
| Q4 | 先修隐患 | **已在 v28c 完成** |
| Q5 | 出厂 p4 数值 | **用户已提供 MBR 读回**：p4 = 16,004,096 / 41,798,656，与推算一致 |
| Q6 | p1 要不要保留 | **用户答复：不需要**；恢复出厂靠整盘备份写回；整盘重分可能涉及 MBR/GPT 转换 → r3 |

## 8. 整盘镜像写回 + 读写速度（R 阶段，2026-12-05 已实现，未构建、未上设备）

**页面**：备份页新增“写回完整 eMMC 镜像”卡片（`backup.html` 静态声明，`restore.js` 驱动；main.js 未改，不加侧边栏入口——用户 2026-12-05 指定）。浏览器用 `File.slice()` 切段，不需要先在 PC 上切文件。

**接口（`cmd_pa220_web.c`，“R stage: full-image restore”）**：
| 请求 | 内容 | 结果 / 错误码 |
|---|---|---|
| `POST /restore/plan` | multipart：`size`（文件字节数，512 对齐）、可选 `length`（从 LBA 0 起写入的字节数，512 对齐，≤ size，≤ 卡容量）、`allow_p2=1`（必填）、`name` | 不写盘。返回 `segment`（16 MiB）、`segments`、`done`、`confirm` = `RESTORE-%08x`、`map`（已校验段位图，hex）、`format`、`current`（实时表）。同一 size/length/容量/文件名再次 plan → 同一令牌，续传。plan 会撤销已武装的固件写入和重分区计划。错误：`p2_protected`、`bad_size`、`too_large`、`storage_unavailable` |
| `POST /restore/segment?i=&c=&t=` | 原始请求体（非 multipart）= 第 i 段，`c` = 8 位 hex CRC32，`t` = 令牌；落到 RAM 加载区（会覆盖已暂存的固件镜像，相应武装状态清零） | 校验长度和 CRC → 擦除（只擦完整 1024 扇区 group，从不擦 group 0）→ 512 KiB 块经对齐 staging 写入并逐块回读。返回 `index`、`verified`、`replay`、`zero_skipped`、`erase_ms`、`write_ms`；第 0 段另带 `format` + `table` |
| `POST /restore/zero?i=&t=` | 无请求体：第 i 段全零（页面检测到全零就不上传） | 擦除后读回为零的块不再写，否则写零并回读 |

规则：令牌不符 `confirm_mismatch`；越界 `bad_offset`；没有 plan `not_planned`；第 0 段必须在其余段全部校验后才接受（`order`），段内先写 LBA 1 之后的部分，**LBA 0 最后单独写**（提交点：中断时盘上仍是旧分区表）；已校验的段再次提交 → `replay:1`，不重写（网络重试安全）。完成后：旧盘是 GPT 而镜像是 MBR 时清掉最后 33 扇区（残留备份 GPT）；撤销所有武装状态；重新扫描分区表并返回。状态只在 RAM 中，断电后重新 plan 从头开始（已写的段会重写）。串口：`[web] restore plan…`、`restore seg i/n lba= sectors= erase=ms write+verify=ms zero_skipped=`、`restore complete: <fmt>, N partitions`。

**页面流程**：选择文件 → 读取镜像自身的分区表（MBR + EBR 链 / GPT 条目）算出“写到最后一个分区末尾”的长度（默认；也可选整个文件或自定义 MiB）→ 显示文件、大小、卡容量、镜像分区表、写入量、段数 → 勾选“我确认整个 eMMC（包括 part2 和分区表）将被覆盖” → 开始写回（二次确认对话框）→ plan → 按段 1..n−1、最后第 0 段发送（读下一段与上传当前段并行；断线最多重试 3 次）→ 圆形进度 → 完成后显示 eMMC 当前分区表。“本段完成后停止”可中断；重新选择同一文件即续传。

**测试**：`tests/host/http_lifecycle/test_restore.c`（RESTORE 37 项：拒绝路径、顺序、CRC、重放、全零段（擦除读回 0 时不写、读回 0xff 时写零）、group 对齐擦除、LBA 0 最后写、续传令牌；GPT→MBR 清尾没有 host 测试，未验证）；模拟器浏览器流程 `tests/host/web-emu/audit/restore.js`（40 MiB 镜像，中断 + 续传，用模拟器专用 `GET /__emu/mmc-crc` 核对盘上内容 CRC，中英文通过）。

**速度（R-a，提交 c6a010da）**：TCP 接收缓冲 4 KiB → 32 KiB（无窗口缩放），应用读走 ≥ 8 KiB 时由 `tcp_core_poll` 发窗口更新 ACK；修复 `inflight_len` 为 u8 的 bug（1460 被记成 180，丢包后永远不会正确重传——可能是上传偶发卡住的原因，未验证）。eMMC 侧：整盘写回按 group 擦除、全零块跳过写入。设备速度未验证（K8 基线约 1.3 MB/s 上传，约 35 MB/s 写）。29.6 GB 整盘若按 1.3 MB/s 约 6 小时，按“写到最后一个分区末尾”且空闲区为零时会少很多。

## 9. 设备测试清单（P3，构建后执行；全部未验证）

先做整盘 eMMC 备份和 SPI 备份。建议按顺序：

1. **刷 U-Boot**：U-Boot 更新页写入新 bin，重启后进 web 恢复。
2. **不重分区的默认流程**（等于 v28c 行为 + bootcmd）：firmware 页上传 OpenWrt initramfs → 安装选项显示 p3（p1 空间不足、p2 受保护均为灰色）→ 提示里的命令应为 `mmc read 0x21000000 0x7a21c0 0x17138 && bootoctlinux 0x21000000 numcores=4 endbootargs mem=0`（与现在手工设置的相同）→ 点「更新」→ 完成态显示“bootcmd 已设置为 …”。串口应有 `[web] mmc region erase lba=8004032 sectors=94208`（不再是 94520 向上取整）和 `[web] bootcmd -> …`。重启后应能正常进 OpenWrt。
3. **R1 重分区**（只动 p4 扩展区；会使 p5–p8 数据不可访问）：重新分区… → 范围“p3 之后” → 例如 1024 + 留空 → 预览：当前表 p5–p8 标红，新表 p5 = 16005120 / 1.00 GiB、p6 = 18104320 起剩余 → 勾选“我已备份” → 写入分区表 → 状态行“已写入并校验通过，目标已设为 p5”。串口：`ebr lba=18102272 ok`、`ebr lba=16004096 ok`、`mbr committed`、`table verified (5 partitions)`。然后可选写镜像到 p5 并重启验证启动。
4. 回到 U-Boot 命令行核对：`mmc part`（或 `mmc read 0x20000000 0 1; md.b 0x200001be 0x40`），以及在 OpenWrt 里 `fdisk -l /dev/mmcblk0`，分区应与新表一致。
5. （可选，破坏性）R3 整盘：只在确有整盘备份时测试。
6. 恢复：如需回到出厂表，用整盘备份写回（v30 起在备份页“写回完整 eMMC 镜像”，见 §8；之前只能用 dd 等外部手段）。
7. **v30（R 阶段）**：备份页先下载整盘 eMMC 备份（或用已有的 dd 备份）→ 同页“写回完整 eMMC 镜像”选择该文件 → 默认“写到最后一个分区末尾”→ 勾选 → 开始写回；中途点“本段完成后停止”再重新选择同一文件，应显示“续传：已有 k/n 段校验通过”；完成后表格应与备份时的分区表一致，串口 `restore complete: DOS/MBR, 8 partitions`。同时记录串口每段 `erase=`/`write+verify=` 和总用时，作为速度数据。

