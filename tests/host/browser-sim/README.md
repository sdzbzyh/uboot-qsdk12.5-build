# browser-sim: 浏览器级复现环境（K8 v24 证据链）

用 jsdom + undici(真实 fetch) 跑设备原版 main.js + firmware.html，
mock 服务器按 HAR 契约回放 /mmc/plan、/result、/mmc/apply。

复现 v22/v23 设备行为（0 apply、无报错、轮询永续）：
- `node mock-server.js`（默认 8099）+ `node run.js`
- mock 的 armedBody 末尾括号数即缺陷 A 开关：`}}}` 合法 → apply 连发；
  `}}` 损坏 → armed 分支永不执行（与设备 HAR 完全一致）。

依赖：`npm i jsdom`（Node ≥18，内置 fetch）。
文件：mock-server.js（回放服务器）、run.js（15s 驱动 + fetch 全程插桩）、
diag.js（DOM 存活探针：证明 main.js render() 抹掉静态 #mmcApply）。
