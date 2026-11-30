# K2 实现记录：Web 服务端多分段响应 + gzip 静态资源框架（2026-11-30）

状态：**实现完成；Host 回归全绿；目标构建随 Actions 验证**。K3 将用原版 uBootKit
资产替换占位资产并重新生成。

## 设计

1. **资产管线（fsdata）**
   - `u-boot/include/net/pa220_fsdata.h`：`struct pa220_fsdata_asset`
     （uri / content_type / data / u32 length / flags），`pa220_fsdata_find()`
     精确匹配（无规范化、无前缀、无文件系统）。
   - `u-boot/net/pa220_fsdata.c`：**生成文件**，由
     `scripts/generate-pa220-fsdata.py` 从 `assets/pa220-fsdata/` 产出；文本资产
     构建期 gzip（`mtime=0` 确定性压缩），设备侧直接回送
     `Content-Encoding: gzip`，永不在设备解压。生成器幂等（字节一致即 verify）
     并在头注释内嵌输入 SHA-256 清单。
   - K2 占位资产 4 个（全部 gzip）：`/`（index.html 784B→478B）、`/style.css`
     （480B→305B）、`/main.js`（1028B→504B）、`/404.html`（315B→241B）；
     index/main.js 演示 `/api/*` 消费与主题切换，风格沿 uBootKit 暗色方向。

2. **头构建器重构（http_handler）**
   - 新公开 `http_handler_build_header()`：仅构造响应头（HTTP/1.0 兼容、
     可选 `Content-Encoding`、**u32 Content-Length**——为 K3 的 283KB main.js
     铺路、HEAD 完整通告长度、405 Allow）。`build_response()` 改为调用它后拼
     body，行为不变，既有测试全部继续通过。

3. **流式发送（cmd_pa220_web）**
   - 新增响应体源：`pa220_web_body_data/len/off`（u32 偏移），资产体直接从
     生成表发送，零拷贝。
   - `pa220_web_service_tx` 三阶段：头缓冲（u16）→ 体源（u32，逐 MSS 段、
     逐 ACK、零窗口保持偏移）→ FIN（既有）。防御性不变量（accepted 越界
     fail-closed）两段都保留。
   - 分发规则：GET/HEAD 命中资产表 → 200 资产；未命中且动态路由也未命中 →
     404 + `/404.html` 资产（缺失则回落文本）；**非 GET/HEAD 一律走动态
     handler**（400/405 语义不放宽；资产绝不服务写方法）；`/` 资产优先于
     动态 home（动态 home 保留为资产缺失时的回落，K3 移植后再决定去留）。

4. **构建集成**
   - `patches/pa220/0013-pa220-fsdata-makefile.patch`（生成器
     `scripts/generate-pa220-fsdata-makefile-patch.py`，临时 index，锚点为
     0011 引入的 `pa220_ubootenter.o` 行）；RAM 链（跳过 0012）与 product 链
     （0001–0013）正逆 apply 均验证。
   - `build-pa220.sh`：构建前运行 fsdata 生成器（字节校验已提交输出）、staging
     `pa220_fsdata.c`、校验 0013。
   - workflow：required objects 11→12（`net/pa220_fsdata.o`）、最终符号加
     `pa220_fsdata_find`、N32 重定位链接含 `pa220_fsdata.o`、paths 加
     `assets/pa220-fsdata/**` 与两个生成器脚本；host 步骤因 run.sh 扩展自动
     覆盖新测试。

## 验证

- **Host**（tests/host/http_lifecycle/）：
  - 新 `test_fsdata.c`：表查找精确语义（前缀/后缀/大小写/空/NULL 全拒绝）、
    gzip magic、头构建器（gzip 编码、u32 长度 283435、HEAD 通告、405 Allow、
    HTTP/1.0、容量不足 fail-closed）——41 checks 0 failures。
  - `test_foreground.c` 扩展 7 个整轮生命周期场景：GET /style.css（响应字节与
    资产逐字节相等）、GET /（**多分段**：536B MSS 下 ≥2 个 PSH 段 + 字节相等）、
    GET /definitely-missing（404 + 404.html 资产逐字节相等）、HEAD（头-only、
    完整 CL）、POST /style.css（文本 404、无资产）、POST /api/status（405+Allow）、
    原 /api/board 动态路径（回归）——FOREGROUND PASS。
  - sanitizer：service 236/0、timewait 38/0+98/0，ASan/UBSan 无告警。
- **目标构建**：双链补丁重放 PASS；Actions 跑 RAM+product 双构建（校验
  `pa220_fsdata.o` 存在、N32 链接、最终符号）。

## 排障记录

1. 生成的 `pa220_fsdata_find()` 初版把 `uri_len` 作为跨条目状态——第一条目
   消耗后其余条目全部跳过；Host 复现后改为每条目独立 `probe/remaining`。
   正是 Host 测试的价值所在。
2. `404.html` 长度 9 字节，分发处误传 8（off-by-one）→ 404 资产从未命中；
   测试字节级断言直接暴露。
3. 测试计数器基线：多轮场景中 `watchdog_resets`/`psh_segments` 必须在
   reset_exchange 内清零（基线取自上一轮导致 delta 错）。
4. POST 语义澄清：handler 对未知 URI 先 404 再查方法；POST 资产 URI → 文本
   404（无资产），POST 已知路由 → 405。测试按此校准。

## K3 入口

- 替换 `assets/pa220-fsdata/` 为原版 uBootKit 资产（fsdata 12 文件 + pig HTML）
  → 重跑生成器 → 更新 `ASSET_MAP` 的 URI/类型映射 → fsdata 表自动扩展；
  main.js gz 预计 >64KB，u32 长度与多分段已就绪。
- 页面数据消费继续走 `/api/*`（新端点在 http_handler 路由表扩展）。
