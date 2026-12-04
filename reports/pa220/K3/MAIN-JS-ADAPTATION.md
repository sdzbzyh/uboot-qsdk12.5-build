# K3 main.js PA-220 适配差异（2026-11-30）

`assets/pa220-fsdata/main.js` 源自 uBootKit 固定基线
`chenxin527/uboot-qsdk12.5-build@9ce315735ac88fd0a7c7697bc527a8616ed0a972`
的 `main.js`（GPL-2.0，原始字节经 `SHA256SUMS` 校验一致），随后仅做以下
最小适配。其余字节保持原样（i18n 字符串、主题、各 manager 模块均未改动）；
版权头保留。参考原件存于 `doc/pa220/ui-reference/`（保持上游原始字节）。

## 适配点（K3 时 5 处，净 -1276 字节；K4 追加第 6 处见文末）

1. **导航裁剪**——`getNavigationConfig()`：删除 `update` 组
   （firmware/art/cdt/ptable/simg/uboot，uBootKit 中由服务端模块动态生成，
   PA-220 本阶段无对应端点）与 `debrick` 组（mibib/initramfs，同上）；
   `system` 组删除 mac/env/backup/webterm 四项（写类端点暂不提供，
   见 UI-PARITY-SOURCE-STUDY 第 3 节）。保留：`overview`（sysinfo、syslog）
   与 `system`（settings、network）。
2. **重启项禁用**——`getRebootConfig()` 返回 `null`（reboot 端点暂不提供）。
3. **重启渲染守卫**——侧边栏构建处 `if (this.rebootItem)` 守卫
   `createRebootSection()` 调用（与 2 配对）。
4. 被裁剪页面的 path→page-id 映射（`pathMap`）保留未动：它们是死映射，
   页面不存在时不会被命中，保持 diff 最小。
5. 无其他改动：`fetch/ajax` 调用点、i18n 表、主题逻辑、上传/webterm/env/
   backup 管理器代码均原样保留（对应页面不嵌入，代码不会执行）。

## K4 追加适配（2026-11-30，K4 阶段）

6. **恢复 update 导航组**（K4 上传页上线）：`getNavigationConfig()` 在
   `system` 组前重新插入 `update` 组，仅含
   `{ path: "/firmware.html", labelKey: "nav.firmware", id: "firmware" }`
   一项；art/cdt/ptable/simg/uboot 与 debrick 组（mibib/initramfs）仍不提供。
   所涉 i18n 键（nav.update/nav.firmware）为 uBootKit 原表既有键。

## 服务端配套语义（http_handler 路由）

- 提供（GET/HEAD）：`/version`、`/sysinfo`、`/network/info`、
  `/syslog/poll`（另有既有 `/api/*` 只读端点）。
- 不提供（未路由，fail-closed 404）：`/env/*`、`/mac/*`、`/network/set`、
  `/network/reset`、`/backup`、`/upload`、`/webterm/*`、`/reboot` 及全部
  分区页面。UI 点击对应按钮会在状态栏显示 "HTTP 404"，不虚设成功。

## 完整 unified diff

```diff
--- doc/pa220/ui-reference/uBootKit-fsdata-9ce315735ac88fd0a7c7697bc527a8616ed0a972/main.js	2026-11-30 06:16:16.041564539 +0000
+++ assets/pa220-fsdata/main.js	2026-11-30 10:24:55.246393464 +0000
@@ -349,15 +349,9 @@
      * 重启功能配置（独立一级菜单）
      */
     getRebootConfig() {
-        return {
-            titleKey: "nav.reboot",
-            id: "reboot",
-            path: "/reboot.html",
-            // 点击时弹出确认框，确认后跳转到 reboot.html
-            onClick: () => {
-                return confirm(t("reboot.confirm"));
-            }
-        };
+        // PA-220 adaptation: no reboot endpoint in this phase; the sidebar
+        // skips the item via the guarded createRebootSection() call.
+        return null;
     }
 
     /**
@@ -372,33 +366,11 @@
                     { path: "/syslog.html", labelKey: "nav.syslog", id: "syslog" }
                 ]
             },
-            update: {
-                titleKey: "nav.update",
-                items: [
-                    { path: "/firmware.html", labelKey: "nav.firmware", id: "firmware" },
-                    { path: "/art.html", labelKey: "nav.art", id: "art" },
-                    { path: "/cdt.html", labelKey: "nav.cdt", id: "cdt" },
-                    { path: "/ptable.html", labelKey: "nav.ptable", id: "ptable" },
-                    { path: "/simg.html", labelKey: "nav.simg", id: "simg" },
-                    { path: "/uboot.html", labelKey: "nav.uboot", id: "uboot" }
-                ]
-            },
-            debrick: {
-                titleKey: "nav.debrick",
-                items: [
-                    { path: "/mibib.html", labelKey: "nav.mibib", id: "mibib" },
-                    { path: "/initramfs.html", labelKey: "nav.initramfs", id: "initramfs" }
-                ]
-            },
             system: {
                 titleKey: "nav.system",
                 items: [
                     { path: "/settings.html", labelKey: "nav.settings", id: "settings" },
                     { path: "/network.html", labelKey: "nav.network", id: "network" },
-                    { path: "/mac.html", labelKey: "nav.mac", id: "mac" },
-                    { path: "/env.html", labelKey: "nav.env", id: "env" },
-                    { path: "/backup.html", labelKey: "nav.backup", id: "backup" },
-                    { path: "/webterm.html", labelKey: "nav.webterm", id: "webterm" }
                 ]
             }
         };
@@ -471,7 +443,8 @@
             navContainer.appendChild(this.createNavigationSection(sectionKey, sectionConfig));
         });
 
-        navContainer.appendChild(this.createRebootSection());
+        // PA-220 adaptation: reboot item is not provided in this phase.
+        if (this.rebootItem) navContainer.appendChild(this.createRebootSection());
 
         this.sidebarElement.appendChild(navContainer);
 
```
