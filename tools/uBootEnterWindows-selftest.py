#!/usr/bin/env python3
"""PC 侧 uBootEnter / uBootEnterWindows 自测工具（不需要 PA-220 设备）。

以纯标准库模拟 PA-220 product U-Boot 的应答行为：
  1. 每 0.3 秒发出 UBOOT:ABORTED 回复（源端口 37541，目的端口 37540）——
     同时发 127.0.0.1（本机回环，保证收到）与 255.255.255.255（模拟线上广播）；
  2. 在 TCP 80 上提供 /version（内容以 "U-Boot" 开头）与一个自测首页。

用法（Windows，管理员 PowerShell）：
  python uBootEnterWindows-selftest.py

随后另开一个窗口运行作者的 uBootEnter.py（或 uBootEnterWindows 里的启动脚本）。
预期：工具三个阶段全部通过并自动打开浏览器，显示本脚本的自测页面。
这证明 PC 侧工具链（Python 环境、Npcap/scapy、HTTP 检测）工作正常；
与设备无关的失败只会是 PC 侧问题。

注意：TCP 80 被占用（IIS 等）时本脚本报错退出；请先释放端口。
"""
import http.server
import socket
import socketserver
import sys
import threading
import time

REPLY_PAYLOAD = b"UBOOT:ABORTED"
REPLY_SRC_PORT = 37541   # 设备回复的源端口
REPLY_DST_PORT = 37540   # 设备回复的目的端口（工具监听处）
SEND_INTERVAL = 0.3      # 与设备侧节奏一致
HTTP_PORT = 80
VERSION_TEXT = "U-Boot 2013.07 (PA-220 uBootEnter selftest)\n"


def responder():
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    try:
        sock.bind(("", REPLY_SRC_PORT))
    except OSError as exc:
        print("[selftest] UDP 端口 %d 绑定失败: %s" % (REPLY_SRC_PORT, exc))
        print("[selftest] 请关闭占用该端口的程序后重试。")
        sys.exit(1)
    print("[selftest] UDP 回复线程已启动（源端口 %d）" % REPLY_SRC_PORT)
    while True:
        for target in (("127.0.0.1", REPLY_DST_PORT),
                       ("255.255.255.255", REPLY_DST_PORT)):
            try:
                sock.sendto(REPLY_PAYLOAD, target)
            except OSError as exc:
                print("[selftest] 发送到 %s 失败: %s" % (target[0], exc))
        time.sleep(SEND_INTERVAL)


class SelftestHandler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/version":
            body = VERSION_TEXT.encode()
            ctype = "text/plain; charset=utf-8"
        else:
            body = ("<h1>PA-220 uBootEnter selftest</h1>"
                    "<p>PC-side tool chain OK.</p>").encode()
            ctype = "text/html"
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, fmt, *args):
        print("[selftest] HTTP: %s" % (fmt % args))


def main():
    try:
        threading.Thread(target=responder, daemon=True).start()
    except Exception as exc:
        print("[selftest] 回复线程启动失败: %s" % exc)
        sys.exit(1)

    socketserver.TCPServer.allow_reuse_address = True
    try:
        server = socketserver.ThreadingTCPServer(("0.0.0.0", HTTP_PORT),
                                                 SelftestHandler)
    except OSError as exc:
        print("[selftest] TCP %d 监听失败: %s" % (HTTP_PORT, exc))
        print("[selftest] 请以管理员运行，或释放 80 端口后重试。")
        sys.exit(1)
    print("[selftest] HTTP 服务已启动: http://127.0.0.1/  (/version 可用)")
    print("[selftest] 现在请在另一个窗口运行 uBootEnter.py，")
    print("[selftest] 预期其三个阶段全部通过并自动打开浏览器。")
    print("[selftest] 按 Ctrl+C 停止本自测。")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n[selftest] 已停止。")


if __name__ == "__main__":
    main()
