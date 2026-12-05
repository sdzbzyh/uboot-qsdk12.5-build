/*
 * K2 host test: generated fsdata table + large-body response header builder.
 * Pure unit level; no TCP core involvement.
 */
#include <common.h>
#include <net/pa220_fsdata.h>
#include <net/http_request.h>
#include <net/http_handler.h>
#include <stdio.h>
#include <string.h>

static unsigned checks, failures;
#define CHECK(expr) do { checks++; if (!(expr)) { \
 fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); failures++; \
} } while (0)

static const struct pa220_fsdata_asset *find_str(const char *uri)
{
 u16 n = 0;
 while (uri[n]) n++;
 return pa220_fsdata_find(uri, n);
}

static void expect_header(const u8 *out, u16 len, const char *needle)
{
 size_t n = strlen(needle);
 u16 i;
 int found = 0;
 CHECK(len >= n);
 if (len < n) return;
 for (i = 0; i + n <= len; i++)
  if (!memcmp(out + i, needle, n)) { found = 1; break; }
 if (!found) {
  fprintf(stderr, "FAIL header missing: %s\n", needle);
  failures++;
 }
}

static void test_fsdata_table(void)
{
 const struct pa220_fsdata_asset *a;
 CHECK(pa220_fsdata_count() >= 8);
 CHECK(find_str("/") != NULL);
 CHECK(find_str("/style.css") != NULL);
 CHECK(find_str("/main.js") != NULL);
 CHECK(find_str("/404.html") != NULL);
 /* K3: the uBootKit page set PA-220 can back.  Write-feature pages
  * (env/mac/reboot/webterm) intentionally stay out of the table. */
 CHECK(find_str("/network.html") != NULL);
 CHECK(find_str("/settings.html") != NULL);
 CHECK(find_str("/syslog.html") != NULL);
 /* K4: upload page (PA-220 original markup, uBootKit DOM contract). */
 CHECK(find_str("/firmware.html") != NULL);
 a = find_str("/firmware.html");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 CHECK(a && a->data[0] == 0x1f && a->data[1] == 0x8b);
 /* K7.5(A): backup page — the POST /backup export backend exists. */
 CHECK(find_str("/backup.html") != NULL);
 a = find_str("/backup.html");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 CHECK(a && a->data[0] == 0x1f && a->data[1] == 0x8b);
 /* K7.5(C): U-Boot upgrade page — the gated apply backend exists. */
 CHECK(find_str("/uboot.html") != NULL);
 a = find_str("/uboot.html");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 CHECK(a && a->data[0] == 0x1f && a->data[1] == 0x8b);
 /* K7.5: reboot page — POST /reboot answers first, resets after. */
 CHECK(find_str("/reboot.html") != NULL);
 a = find_str("/reboot.html");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 CHECK(a && a->data[0] == 0x1f && a->data[1] == 0x8b);
 /* K8.5: env page served again -- the /env backend now exists. */
 CHECK(find_str("/env.html") != NULL);
 a = find_str("/env.html");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 CHECK(a && a->data[0] == 0x1f && a->data[1] == 0x8b);
 /* K8.6: mac page -- EEPROM TLV backend exists. */
 CHECK(find_str("/mac.html") != NULL);
 a = find_str("/mac.html");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 CHECK(a && a->data[0] == 0x1f && a->data[1] == 0x8b);
 /* K8.6: webterm page -- command list/exec/upload backends exist. */
 CHECK(find_str("/webterm.html") != NULL);
 a = find_str("/webterm.html");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 CHECK(a && a->data[0] == 0x1f && a->data[1] == 0x8b);
 /* v34: boot manager page + script (/api/systems, /boot/plan|apply). */
 a = find_str("/boot.html");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 CHECK(a && a->data[0] == 0x1f && a->data[1] == 0x8b);
 a = find_str("/bootmgr.js");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 CHECK(a && a->length > 32);
 /* exact-match semantics: no prefix, suffix, or case tolerance */
 CHECK(find_str("/style") == NULL);
 CHECK(find_str("/style.cs") == NULL);
 CHECK(find_str("/style.cssx") == NULL);
 CHECK(find_str("/main.js/foo") == NULL);
 CHECK(find_str("/STYLE.CSS") == NULL);
 CHECK(find_str("") == NULL);
 CHECK(pa220_fsdata_find(NULL, 5) == NULL);
 CHECK(pa220_fsdata_find("/style.css", 0) == NULL);
 /* every entry: gzip flag, plausible length, gzip magic when flagged */
 a = find_str("/style.css");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 CHECK(a && a->length > 32);
 CHECK(a && a->data[0] == 0x1f && a->data[1] == 0x8b);
 a = find_str("/main.js");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 CHECK(a && a->data[0] == 0x1f && a->data[1] == 0x8b);
 /* K3: real uBootKit main.js must exceed the u16 range once embedded. */
 CHECK(a && a->length > 50000u);
 a = find_str("/network.html");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 CHECK(a && a->data[0] == 0x1f && a->data[1] == 0x8b);
 a = find_str("/settings.html");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 a = find_str("/syslog.html");
 CHECK(a && (a->flags & PA220_FSDATA_FLAG_GZIP));
 a = find_str("/");
 CHECK(a && a->content_type && strstr(a->content_type, "text/html") != NULL);
}

static void test_header_builder(void)
{
 struct http_request req;
 const struct pa220_fsdata_asset *a;
 u8 out[HTTP_HANDLER_HEADER_CAPACITY];
 u16 len = 0;

 memset(&req, 0, sizeof(req));
 memcpy(req.method, "GET", 3);
 memcpy(req.uri, "/x", 2);
 memcpy(req.version, "HTTP/1.1", 8);

 CHECK(http_handler_build_header(&req, 200, "text/css", "gzip", 305, 0,
                                 out, sizeof(out), &len) == 0);
 expect_header(out, len, "HTTP/1.1 200 OK\r\n");
 expect_header(out, len, "Content-Type: text/css\r\n");
 expect_header(out, len, "Content-Encoding: gzip\r\n");
 expect_header(out, len, "Content-Length: 305\r\n");
 expect_header(out, len, "Connection: close\r\n\r\n");
 CHECK(len == strlen((const char *)out));

 /* u32 Content-Length beyond 16 bits (K3 main.js gz will exceed it). */
 CHECK(http_handler_build_header(&req, 200, "application/javascript",
                                 "gzip", 283435u, 0,
                                 out, sizeof(out), &len) == 0);
 expect_header(out, len, "Content-Length: 283435\r\n");

 /* HEAD advertises the full length even though no body will follow. */
 memset(req.method, 0, sizeof(req.method));
 memcpy(req.method, "HEAD", 4);
 CHECK(http_handler_build_header(&req, 200, "text/css", NULL, 305, 1,
                                 out, sizeof(out), &len) == 0);
 expect_header(out, len, "Content-Length: 305\r\n");
 CHECK(strstr((const char *)out, "Content-Encoding") == NULL);

 /* HTTP/1.0 peer keeps the older version string. */
 memset(req.method, 0, sizeof(req.method));
 memcpy(req.method, "GET", 3);
 memcpy(req.version, "HTTP/1.0", 8);
 CHECK(http_handler_build_header(&req, 200, "text/css", NULL, 5, 0,
                                 out, sizeof(out), &len) == 0);
 expect_header(out, len, "HTTP/1.0 200 OK\r\n");
 memcpy(req.version, "HTTP/1.1", 8);

 /* 405 keeps its Allow header. */
 memset(req.method, 0, sizeof(req.method));
 memcpy(req.method, "POST", 4);
 CHECK(http_handler_build_header(&req, 405, "text/plain", NULL, 19, 0,
                                 out, sizeof(out), &len) == 0);
 expect_header(out, len, "HTTP/1.1 405 Method Not Allowed\r\n");
 expect_header(out, len, "Allow: GET, HEAD\r\n");

 /* Failure paths: NULL args and undersized capacity. */
 memset(req.method, 0, sizeof(req.method));
 memcpy(req.method, "GET", 3);
 CHECK(http_handler_build_header(&req, 200, NULL, NULL, 1, 0,
                                 out, sizeof(out), &len) == -1);
 CHECK(http_handler_build_header(&req, 200, "text/css", NULL, 1, 0,
                                 NULL, sizeof(out), &len) == -1);
 CHECK(http_handler_build_header(&req, 200, "text/css", NULL, 1, 0,
                                 out, 8, &len) == -1);
 /* The real asset table round-trips through the header builder.  Small
  * assets still fit a single packet; the K3 set intentionally includes
  * assets far beyond one MSS, which stream through the service loop
  * (test_foreground byte-compares a full main.js response). */
 a = find_str("/");
 CHECK(a && http_handler_build_header(&req, 200, a->content_type, "gzip",
                                      a->length, 0,
                                      out, sizeof(out), &len) == 0);
 CHECK(len + a->length <= HTTP_HANDLER_TX_CAPACITY);
 a = find_str("/main.js");
 CHECK(a && http_handler_build_header(&req, 200, a->content_type, "gzip",
                                      a->length, 0,
                                      out, sizeof(out), &len) == 0);
 CHECK(len <= HTTP_HANDLER_HEADER_CAPACITY);
 CHECK(len + a->length > HTTP_HANDLER_TX_CAPACITY);
}

int main(void)
{
 test_fsdata_table();
 test_header_builder();
 printf("FSDATA HOST: PASS; checks=%u failures=%u\n", checks, failures);
 return failures ? 1 : 0;
}
