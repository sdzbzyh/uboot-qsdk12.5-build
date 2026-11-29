# P7-3B 安装规划安全加固：拒绝时不保留部分目标

日期：2026-11-29
范围：只读 planner 核心与 Host fixture；没有设备访问或持久化写入。

## 需求和现状

用户要求最终 U-Boot 识别 eMMC 状态，并由用户选择处理与安装方式。此要求已记录为 `doc/pa220/DECISIONS.md` D-031。P7-3A 已有 DOS/MBR、GPT 只读分区盘点；P7-3B 已有 manifest-gated planner。当前生产 `pa220 install dry-run` 仍没有批准的 manifest，必须返回 `NO_APPROVED_MANIFEST`、`UNMAPPED`、`actions=NONE`；未实现用户实际选择界面或写入安装器。

## 发现和修正

此前 planner 在逐组件验证过程中直接填充输出，后续组件失败时，返回错误但 `out.item_count` 和前面已填写的 `out.items` 仍保留。生产 dry-run 调用传入 NULL manifest，会在进入该路径之前拒绝；当前没有证据表明此问题导致过设备写入。对于未来用户选择及其他调用方，错误状态携带部分计划可能造成误用。

本次修正：

- 任一组件检查失败时保留具体拒绝状态，同时清零全部输出 items 和 item_count；不创建额外的栈上完整计划副本。
- 分区 inventory 缺失、损坏、格式不支持或计数不合法时返回已有的 `BAD_PARTITION_TABLE`，不再错误标为 `BAD_MANIFEST`。manifest 自身错误仍返回 `BAD_MANIFEST`；未批准 manifest 优先返回 `NO_APPROVED_MANIFEST`。
- 在头文件注明非 OK、非 NULL 输出的空计划契约。仍无写盘接口、默认目标选择或被批准的真实 manifest。

## Host 验证

- 先添加回归并在修复前运行，观测 **8 项失败**，包括 GPT 第二组件类型不匹配、第二组件完整性失败、目标重复、源范围重叠、容量不足时残留部分计划，以及分区状态错误分类。
- 修复后 native GCC `-std=gnu99 -Wall -Wextra -Werror`：**38 assertions / 0 failures**。
- 同一 fixture 的 AddressSanitizer + UndefinedBehaviorSanitizer：**38 assertions / 0 failures**。
- 既有分区 inventory Host 和 ASan/UBSan：PASS。现有前台 HTTP/生命周期 Host 回归也通过；这些不证明 eMMC 用户界面或安装功能已完成。
- 测试使用合成数据、approved synthetic manifest 和 mock/纯内存数据，不代表存在已批准的真实 manifest。

## 未完成

- 本次未运行 OCTEON N32 目标编译或完整 U-Boot 链接；GitHub Release asset 的下载尝试在重定向后返回 EOF，原因未确认，SDK 未取得。既有历史构建和实机记录只适用于原先镜像，不覆盖本次修改。
- 未重新做 PA-220 实机验证、未读取当前设备 eMMC，也未启动原厂 PAN-OS。
- 后续需设计并验收真实介质状态呈现、用户选择、兼容性证据与持久化事务；P8 写入操作仍须独立审查和明确授权。当前主线仍为 P4-7。
