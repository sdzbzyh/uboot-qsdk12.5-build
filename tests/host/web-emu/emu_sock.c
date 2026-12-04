/*
 * PA-220 web emulator: plain POSIX socket side.  Kept in its own
 * translation unit so the host libc socket headers never meet the
 * U-Boot headers the backend TU is compiled against.
 * SPDX-License-Identifier: GPL-2.0+
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

static int emu_listen_fd = -1;

int emu_sock_listen(int port)
{
	struct sockaddr_in a;
	int one = 1;

	emu_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (emu_listen_fd < 0)
		return -1;
	setsockopt(emu_listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons((unsigned short)port);
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(emu_listen_fd, (struct sockaddr *)&a, sizeof(a)) ||
	    listen(emu_listen_fd, 16))
		return -1;
	return 0;
}

/* Accept one connection and read one full HTTP request (headers plus a
 * Content-Length body).  Returns the fd, fills *req / *len (malloc'd). */
int emu_sock_accept_request(unsigned char **req, unsigned *len)
{
	size_t cap = 65536, n = 0, need = 0, hdr_end = 0;
	unsigned char *buf;
	int fd;

	fd = accept(emu_listen_fd, NULL, NULL);
	if (fd < 0)
		return -1;
	buf = malloc(cap);
	for (;;) {
		ssize_t r;

		if (n == cap) {
			cap *= 2;
			buf = realloc(buf, cap);
		}
		r = read(fd, buf + n, cap - n);
		if (r <= 0)
			break;
		n += (size_t)r;
		if (!hdr_end) {
			size_t i;

			for (i = 3; i < n; i++)
				if (!memcmp(buf + i - 3, "\r\n\r\n", 4)) {
					hdr_end = i + 1;
					break;
				}
			if (hdr_end) {
				char *p = (char *)buf, *e = (char *)buf + hdr_end;
				size_t cl = 0;

				for (; p < e; p++)
					if ((p == (char *)buf || p[-1] == '\n') &&
					    !strncasecmp(p, "Content-Length:", 15))
						cl = strtoul(p + 15, NULL, 10);
				need = hdr_end + cl;
				if (need > cap) {
					cap = need;
					buf = realloc(buf, cap);
				}
			}
		}
		if (hdr_end && n >= need)
			break;
	}
	*req = buf;
	*len = (unsigned)n;
	return fd;
}

void emu_sock_reply(int fd, const unsigned char *data, unsigned len)
{
	unsigned off = 0;

	while (off < len) {
		ssize_t w = write(fd, data + off, len - off);

		if (w <= 0)
			break;
		off += (unsigned)w;
	}
	shutdown(fd, SHUT_WR);
	close(fd);
}
