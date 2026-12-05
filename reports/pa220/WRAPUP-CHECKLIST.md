# PA-220 U-Boot 收尾清单（2026-12-05 复查）

状态记号：⬜ 未做 · 🟡 需用户决定 · 🔵 需上机反馈 · ✅ 已完成（host 测试 + 模拟器，未上机）

**v34 进度（2026-12-05）**：A1–A6 ✅、B1 ✅、C ✅（`pa220_web_log` 0/1/2）、E ✅、F 的 logo 搬迁 ✅（`assets/brand/panw/`）；A7 按用户决定暂不做；D 放到最后上机。

## A. p3 系统适配（做进 U-Boot）
| # | 项目 | 现状 | 建议 |
|---|---|---|---|
| A1 ✅ | 识别各分区上的系统 | 页面只知道“原始 ELF 写在分区开头” | 后端扫描每个分区：ext2/3/4（超级块 0xEF53）里有没有 `/boot/vmlinux.oct3-mp`、`/vmlinux.oct3-mp`（含 `.bak`）；分区开头是否为原始 ELF。只读 |
| A2 ✅ | 启动项选择 + 保存 bootcmd | v33 只生成 p1 链 + 原始 p3 | 列出 A1 找到的系统，用户选一个 → 生成 bootcmd（ext4 用 `ext4load mmc 0:N`）→ saveenv → 读回核对。位置 🟡 |
| A3 ✅ | 内核 root= 检查 | 无 | 读内核 `CMDLINE:` 区，显示 `root=`；与所在分区不一致时警告（例如未修补的内核在 p3 → 会去挂载 PAN-OS 的 p2） |
| A4 ✅ | 启动时在 RAM 里修正 root=（可选）🟡 | 现在靠 pa220-install-p3 改文件 | 新命令 `pa220boot mmc 0:N`：加载后只在 `CMDLINE:-root=/dev/mmcblk0p<d>` 恰好出现一次时，把 d 改成 N，再 bootoctlinux。这样未修补的官方内核也能从 p3 启动，文件不动 |
| A5 ✅ | 默认 bootcmd（`env default` 后） | 原作者 `CONFIG_BOOTCOMMAND` 只找 p1 | 补丁里追加 p3 ext4 回退 |
| A6 ✅ | 安装页保护已有系统 | firmware 页默认目标 p3；p3 现在是 OpenWrt 系统，原始写入会把它覆盖 | 目标分区有文件系统时显示卷标和内容，需要额外勾选确认；`/result` 无 target 时的默认 p3 也要套用同一检查 |
| A7 | 网页直接安装 p3 系统（可选，较大）🟡 | U-Boot 不能 mkfs / 解 tar.gz | 只能上传现成的 ext4 镜像：单次上传上限 64 MiB（`HTTP_REQ_BODY_MAX`），超过需复用整盘写回的 16 MiB 分段机制。镜像要由 OpenWrt 构建或 CI 生成，归入 OpenWrt 定制阶段 |

## B. 安全 / 正确性
| # | 项目 | 现状 | 建议 |
|---|---|---|---|
| B1 ✅ | eMMC 擦除越界到 p2 | p3 起点 8004032 不在 1024 扇区擦除组边界上；卡会把擦除扩到 8003584，即 p2（PAN-OS sysroot0）末尾 448 扇区。代码先读出、擦完再写回，期间断电 p2 末尾就丢了。串口 `Caution! erase group 0x400` 也来自这里 | 擦除起点向上对齐到组边界（只擦完全落在目标里的组），删掉 head collateral 保存 / 写回。不再写 p2，也不再有 Caution 提示 |
| B2 | main.js 页面表残留 `/cdt.html`、`/ptable.html` | 页面已删除，映射无害 | main.js 冻结，保留不改 |

## C. 串口输出整理 ✅（v34，见 doc/PA220.md“串口输出”）
- 现有约 100 处 `[web]` 输出，每个请求、每个块、每个连接都有。
- 建议 `pa220_web_log` 环境变量：0 = 只留关键事件（服务启动、计划布置、写入完成 + 用时 + CRC、失败、bootcmd、复位），默认 0；1 = 每请求一行；2 = 现在的全部输出。

## D. 未上机验证 🔵
- v34b 已构建（CI 47506607320，sha256 64579c7d…；第一版 v34 150b9aad… 有启动管理页扫描 bug，作废），逐步操作见 `reports/pa220/V34-DEVICE-TEST.md`（T0–T11，覆盖下列全部项目和 v34 新功能）。
- v33：U-Boot 写入用时、备份 / 上传速度、eMMC 写入总用时、bootcmd 链、sysupgrade tar 拒绝。
- P3 重分区（K9 §9 第 3–4 项）。
- 整盘 eMMC 写回 + 续传（K9 §9 第 7 项）。
- 两页“更新并重启”、MAC 写入、环境变量页、网页终端（v28c 清单）。

## E. 文档 ✅（v34）
- `doc/PA220.md`：仍写着“禁止刷入 SPI”“不会执行 saveenv”、窗口 `0x250000–0x39bfff`（现为 0x250000 + 0x200000）。需要整体改成现状。
- `RESUME-NEXT-SESSION.md` §1：还停在 v30。
- `HANDOVER.md`：设备事实（p3 = OpenWrt ext4 系统）、新脚本、K10 目录。
- `tests/host/web-emu/README.md`：核对是否覆盖 v31 之后的页面。
- `reports/pa220/K10/P3-INSTALL.md`：记录用户实机启动成功。

## F. 仓库 / 发布 🟡
- `assets/pa220-fsdata/CMYK`、`RGB`：47 MB logo 源文件（用户上传），不进 fsdata。建议移到 `assets/brand/panw/`，避免和页面资源混在一起。
- 主线 `arena/c9552be4-…` 还停在 45c07fbd；PR #1 按规则不合并。最终交付方式（GitHub Release / 合并）由用户决定。
- `pa220-kernel-p3-inspect.yml`：在默认分支之前只能靠推送触发。

## G. 已知限制（不做）
- U-Boot 不能 mkfs、不能解 tar.gz，从 sysupgrade 包安装仍在 initramfs 里完成（pa220-install-p3）。
- p3 安装上的 sysupgrade 被故意停用，等 OpenWrt 定制阶段。
