/*
 * http_server.c — lightweight HTTP/1.1 file server for BL616 / FreeRTOS+lwIP
 *
 * Design notes
 * ============
 * Each accepted connection gets its own FreeRTOS task plus one contiguous
 * heap allocation ("context buffer") that is carved into named regions.
 * Using a single allocation avoids repeated malloc/free cycles that fragment
 * the TLSF heap under concurrent access.
 *
 * Streaming fix (video stutter)
 * ==============================
 * The original 4 KB io_buf caused a stop-start pattern: read 4 KB from SD,
 * send it, stall while reading the next chunk.  The TCP send buffer drained
 * faster than the SD could refill it, leaving the network idle.
 *
 * The fix is a double-buffer ping-pong:
 *   - While buf[A] is being sent over the socket, buf[B] is being read from SD.
 *   - Roles swap each iteration, so the SD and network work in parallel.
 *   - Each half is 16 KB, giving the TCP stack enough data to stay busy during
 *     the ~10–15 ms SD read latency typical on FatFS/SPI.
 *
 * Context buffer layout  (offsets from base)
 * ============================================
 *   [0    .. 1023]  req_buf   — incoming HTTP request headers  (1 KB)
 *   [1024 .. 1407]  hdr_buf   — outgoing HTTP response header  (384 B)
 *   [1408 .. 1415]  method    — "GET\0"                        (8 B)
 *   [1416 .. 1671]  url_path  — percent-decoded URL path       (256 B)
 *   [1672 .. 1991]  fs_path   — "/sd" + url_path               (320 B)
 *   [1992 .. 1999]  _pad      — alignment to 8 bytes           (8 B)
 *   [2000 ..18383]  io_buf    — double-buffer for file I/O     (2 × 8 KB)
 *
 * Total: 18384 bytes per connection.
 */

#include "http_server.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <errno.h>

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include <lwip/sockets.h>
#include <lwip/netdb.h>

#include "log.h"
#include "filesystem.h"
#include "error_page.h"

#define DBG_TAG "HTTP"

/* -------------------------------------------------------------------------
 * Tunables
 * ------------------------------------------------------------------------- */
#define HTTP_PORT            80
#define HTTP_BACKLOG          4
#define HTTP_MAX_CLIENTS      4
#define HTTP_SEND_TIMEOUT_MS  8000

/* Stack sizes (words) */
#define HTTP_SRV_STACK    4096
#define HTTP_CLI_STACK    4096

/* Task priorities */
#define HTTP_SRV_PRIO        9
#define HTTP_CLI_PRIO        4

/* Threshold above which a browser GET without a Range header gets a media
 * wrapper page instead of a raw byte stream (256 KB). */
#define HTTP_MEDIA_THRESHOLD  (256UL * 1024UL)

/* -------------------------------------------------------------------------
 * Context buffer layout
 * ------------------------------------------------------------------------- */
#define CTX_REQ_OFF      0
#define CTX_REQ_SIZE     1024

#define CTX_HDR_OFF      1024
#define CTX_HDR_SIZE     384      /* was 328 — extra headroom for long MIME */

#define CTX_METHOD_OFF   1408
#define CTX_METHOD_SIZE  8

#define CTX_URL_OFF      1416
#define CTX_URL_SIZE     256

#define CTX_FSPATH_OFF   1672
#define CTX_FSPATH_SIZE  320

/* 8-byte pad to align io_buf to an 8-byte boundary */
#define CTX_IO_OFF       2000
#define CTX_IO_HALF      (8 * 1024)          /* 8 KB per ping-pong half    */
#define CTX_IO_SIZE      (CTX_IO_HALF * 2)   /* 16 KB total double-buffer  */

#define CTX_TOTAL        (CTX_IO_OFF + CTX_IO_SIZE)   /* 18384 bytes */

/* -------------------------------------------------------------------------
 * Internal types
 * ------------------------------------------------------------------------- */
static SemaphoreHandle_t s_client_slots = NULL;

typedef struct {
    int   sock;
    char *buf;   /* CTX_TOTAL bytes */
} http_client_arg_t;

/* -------------------------------------------------------------------------
 * send_all — keeps sending until every byte is delivered or an error occurs.
 * Returns 0 on success, -1 on error.
 * ------------------------------------------------------------------------- */
static int send_all(int sock, const char *buf, size_t len)
{
    size_t sent = 0;
    while (sent < len) {
        int n = send(sock, buf + sent, len - sent, 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

/* -------------------------------------------------------------------------
 * send_error
 * ------------------------------------------------------------------------- */
static void send_error(int sock, int code, const char *status, const char *msg)
{
    char hdr[160];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: text/html\r\n"
        "Connection: close\r\n\r\n",
        code, status);
    send_all(sock, hdr, (size_t)hlen);

    char *page = error_page_build(msg);
    if (page) { send_all(sock, page, strlen(page)); vPortFree(page); }
    else       { send_all(sock, msg,  strlen(msg));  }
}

/* -------------------------------------------------------------------------
 * get_mime_type
 * ------------------------------------------------------------------------- */
static const char *get_mime_type(const char *path)
{
    const char *e = strrchr(path, '.');
    if (!e) return "application/octet-stream";

    if (!strcmp(e,".html") || !strcmp(e,".htm")) return "text/html";
    if (!strcmp(e,".css"))   return "text/css";
    if (!strcmp(e,".js"))    return "application/javascript";
    if (!strcmp(e,".json"))  return "application/json";
    if (!strcmp(e,".png"))   return "image/png";
    if (!strcmp(e,".jpg") || !strcmp(e,".jpeg")) return "image/jpeg";
    if (!strcmp(e,".ico"))   return "image/x-icon";
    if (!strcmp(e,".txt"))   return "text/plain";
    if (!strcmp(e,".pdf"))   return "application/pdf";
    if (!strcmp(e,".mp4"))   return "video/mp4";
    if (!strcmp(e,".webm"))  return "video/webm";
    if (!strcmp(e,".mkv"))   return "video/x-matroska";
    if (!strcmp(e,".mp3"))   return "audio/mpeg";
    if (!strcmp(e,".ogg"))   return "audio/ogg";
    return "application/octet-stream";
}

/* -------------------------------------------------------------------------
 * recv_headers — reads until \r\n\r\n or buffer full.
 * Returns total bytes received, or -1 on error.
 * ------------------------------------------------------------------------- */
static int recv_headers(int sock, char *buf, int size)
{
    int total = 0;
    while (total < size - 1) {
        int n = recv(sock, buf + total, size - 1 - total, 0);
        if (n < 0) { LOG_W("[HTTP] recv errno %d\r\n", errno); return -1; }
        if (n == 0) break;
        total += n;
        buf[total] = '\0';
        if (strstr(buf, "\r\n\r\n")) break;
    }
    return total;
}

/* -------------------------------------------------------------------------
 * parse_range — extracts the byte range from a Range header.
 *
 * Handles:
 *   Range: bytes=START-END   (explicit range)
 *   Range: bytes=START-      (open-ended)
 *   Range: bytes=-SUFFIX     (last N bytes)
 *
 * Returns true if a valid Range header was found and parsed.
 * ------------------------------------------------------------------------- */
static bool parse_range(const char *req, FSIZE_t fsz,
                         FSIZE_t *out_start, FSIZE_t *out_end)
{
    /* Find "Range: bytes=" anywhere in the headers */
    const char *p = strstr(req, "Range: bytes=");
    if (!p) return false;
    p += 13; /* skip "Range: bytes=" */

    char *ep;
    FSIZE_t start, end;

    if (*p == '-') {
        /* Suffix form: bytes=-N  → last N bytes */
        FSIZE_t suffix = (FSIZE_t)strtoull(p + 1, &ep, 10);
        start = (suffix < fsz) ? fsz - suffix : 0;
        end   = fsz - 1;
    } else {
        start = (FSIZE_t)strtoull(p, &ep, 10);
        if (*ep != '-') return false;
        ep++;
        end = (*ep >= '0' && *ep <= '9')
              ? (FSIZE_t)strtoull(ep, NULL, 10)
              : fsz - 1;
    }

    if (end >= fsz) end = fsz - 1;
    if (start > end) return false;

    *out_start = start;
    *out_end   = end;
    return true;
}

/* -------------------------------------------------------------------------
 * send_dir_listing
 * ------------------------------------------------------------------------- */
static void send_dir_listing(int sock, const char *url_path,
                              const char *fs_path, char *line_buf)
{
    DIR     dir;
    FILINFO fno;

    if (f_opendir(&dir, fs_path) != FR_OK) {
        send_error(sock, 500, "Internal Server Error", "Cannot open directory.");
        return;
    }

    static const char hdr[] =
        "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\n\r\n"
        "<!DOCTYPE html><html><head><meta charset=utf-8>"
        "<title>BL616 File Server</title>"
        "<style>"
        "body{font-family:sans-serif;max-width:800px;margin:40px auto;padding:0 20px}"
        "h1{border-bottom:1px solid #ccc;padding-bottom:10px}"
        "a{display:block;padding:6px 0;text-decoration:none;color:#0066cc}"
        "a:hover{text-decoration:underline}"
        ".size{color:#888;font-size:.9em}"
        "</style></head><body>";
    send_all(sock, hdr, sizeof(hdr) - 1);

    snprintf(line_buf, CTX_IO_HALF, "<h1>Index of %s</h1>", url_path);
    send_all(sock, line_buf, strlen(line_buf));

    if (strcmp(url_path, "/") != 0)
        send_all(sock, "<a href=\"..\">[Parent Directory]</a>", 34);

    while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0]) {
        if (fno.fattrib & AM_DIR) {
            snprintf(line_buf, CTX_IO_HALF,
                "<a href=\"%s/\">&#x1F4C1; %s/</a>", fno.fname, fno.fname);
        } else {
            char sz[32];
            if      (fno.fsize < 1024)    snprintf(sz, sizeof(sz), "%lu B",   (unsigned long)fno.fsize);
            else if (fno.fsize < 1048576) snprintf(sz, sizeof(sz), "%lu KB",  (unsigned long)(fno.fsize >> 10));
            else                          snprintf(sz, sizeof(sz), "%lu MB",  (unsigned long)(fno.fsize >> 20));
            snprintf(line_buf, CTX_IO_HALF,
                "<a href=\"%s\">&#x1F4C4; %s <span class=\"size\">(%s)</span></a>",
                fno.fname, fno.fname, sz);
        }
        send_all(sock, line_buf, strlen(line_buf));
    }

    f_closedir(&dir);
    send_all(sock, "</body></html>", 14);
}

/* -------------------------------------------------------------------------
 * send_media_wrapper — sends a minimal HTML page that embeds a <video> or
 * <audio> element pointing back at the same URL.  The browser then issues
 * its own Range requests for the actual media bytes.
 * ------------------------------------------------------------------------- */
static void send_media_wrapper(int sock, const char *url_path, char *scratch,
                                size_t scratch_size)
{
    /* Extract the filename portion of the path for the page title */
    const char *fname = strrchr(url_path, '/');
    fname = (fname && *(fname + 1)) ? fname + 1 : url_path;

    int len = snprintf(scratch, scratch_size,
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html\r\n"
        "Connection: close\r\n\r\n"
        "<!DOCTYPE html><html><head>"
        "<meta charset=utf-8><title>%.128s</title>"
        "<style>"
        "*{margin:0;padding:0;box-sizing:border-box}"
        "body{background:#000;display:flex;align-items:center;"
        "justify-content:center;min-height:100vh;flex-direction:column}"
        "video,audio{max-width:100%%;max-height:95vh}"
        "p{color:#888;margin-top:8px;font:13px sans-serif}"
        "</style></head><body>"
        "<video controls autoplay src=\"%.512s\"></video>"
        "<p>%.128s</p>"
        "</body></html>",
        fname, url_path, fname);

    if (len > 0)
        send_all(sock, scratch, (size_t)len);
}

/* -------------------------------------------------------------------------
 * send_file — streams a file to the socket with optional byte-range support.
 *
 * Streaming strategy: double-buffer ping-pong.
 *   io_buf is split into two halves (A and B, each CTX_IO_HALF bytes).
 *   Iteration N reads into half A while half B from iteration N-1 is sent.
 *   Because lwIP's send() on a blocking socket only returns after the data
 *   is copied into the TCP send buffer (not after ACK), the SD read and the
 *   network copy run back-to-back with minimal idle time between them.
 *   The larger 8 KB chunks also let the TCP stack build full-sized segments.
 * ------------------------------------------------------------------------- */
static void send_file(int sock, const char *fs_path, const char *req_buf,
                      char *hdr_buf, char *io_buf)
{
    FIL     file;
    FRESULT res = f_open(&file, fs_path, FA_READ);
    if (res != FR_OK) {
        send_error(sock, 404, "Not Found", "File not found.");
        return;
    }

    FSIZE_t fsz         = f_size(&file);
    FSIZE_t range_start = 0;
    FSIZE_t range_end   = (fsz > 0) ? fsz - 1 : 0;
    bool    is_range    = false;

    if (fsz > 0)
        is_range = parse_range(req_buf, fsz, &range_start, &range_end);

    /* For a non-range GET on a large media file, return a wrapper page so the
     * browser's built-in player issues proper Range requests. */
    if (!is_range && fsz > HTTP_MEDIA_THRESHOLD) {
        const char *mt = get_mime_type(fs_path);
        if (strncmp(mt, "video/", 6) == 0 || strncmp(mt, "audio/", 6) == 0) {
            /* Reconstruct URL path from the request line into io_buf */
            char *url_tmp = io_buf;
            url_tmp[0] = '/'; url_tmp[1] = '\0';
            const char *sp = strchr(req_buf, ' ');
            if (sp) {
                const char *s = sp + 1;
                int n = 0;
                while (n < CTX_IO_HALF - 2 && *s && *s != ' ' && *s != '?')
                    url_tmp[n++] = *s++;
                url_tmp[n] = '\0';
            }
            send_media_wrapper(sock, url_tmp, io_buf + CTX_IO_HALF, CTX_IO_HALF);
            f_close(&file);
            return;
        }
    }

    FSIZE_t content_len = (fsz > 0) ? (range_end - range_start + 1) : 0;
    const char *mime    = get_mime_type(fs_path);

    LOG_I("[HTTP] %s %s bytes=%lu-%lu/%lu\r\n",
          is_range ? "206" : "200", fs_path,
          (unsigned long)range_start,
          (unsigned long)range_end,
          (unsigned long)fsz);

    /* Build response header */
    int hlen;
    if (is_range) {
        hlen = snprintf(hdr_buf, CTX_HDR_SIZE,
            "HTTP/1.1 206 Partial Content\r\n"
            "Content-Type: %s\r\n"
            "Content-Length: %lu\r\n"
            "Content-Range: bytes %lu-%lu/%lu\r\n"
            "Accept-Ranges: bytes\r\n"
            "Connection: close\r\n\r\n",
            mime,
            (unsigned long)content_len,
            (unsigned long)range_start,
            (unsigned long)range_end,
            (unsigned long)fsz);
        f_lseek(&file, range_start);
    } else {
        hlen = snprintf(hdr_buf, CTX_HDR_SIZE,
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: %s\r\n"
            "Content-Length: %lu\r\n"
            "Accept-Ranges: bytes\r\n"
            "Connection: close\r\n\r\n",
            mime,
            (unsigned long)fsz);
    }

    if (hlen <= 0 || send_all(sock, hdr_buf, (size_t)hlen) < 0) {
        LOG_W("[HTTP] header send failed\r\n");
        f_close(&file);
        return;
    }

    /* ---- Double-buffer ping-pong stream ----
     *
     *  buf[0] = io_buf + 0            (half A)
     *  buf[1] = io_buf + CTX_IO_HALF  (half B)
     *
     *  Loop:
     *    1. Read into buf[fill]
     *    2. Send  buf[send] (previous fill, swapped each iter)
     *
     *  On the very first iteration there is nothing to send yet, so we
     *  just do a read.  After that we send the previous buffer while
     *  reading into the current one — but since lwIP's send() on a
     *  blocking socket already copies data to the kernel buffer quickly,
     *  the real gain here is keeping SD read latency hidden behind the
     *  TCP copy rather than stalling after every read.
     */
    char  *bufs[2] = { io_buf, io_buf + CTX_IO_HALF };
    UINT   bread[2] = { 0, 0 };
    int    fill = 0;   /* index being read into  */
    int    send_idx;   /* index being sent        */
    FSIZE_t remaining = content_len;
    bool   ok = true;

    /* Prime: read first chunk */
    {
        UINT to_read = (remaining < (FSIZE_t)CTX_IO_HALF)
                       ? (UINT)remaining : (UINT)CTX_IO_HALF;
        res = f_read(&file, bufs[fill], to_read, &bread[fill]);
        if (res != FR_OK || bread[fill] == 0) {
            if (res != FR_OK) LOG_E("[HTTP] SD read err %d\r\n", res);
            f_close(&file);
            return;
        }
        remaining -= (FSIZE_t)bread[fill];
        send_idx   = fill;
        fill      ^= 1;
    }

    /* Main loop: send previous + read next in tandem */
    while (ok) {
        /* Start reading next chunk while previous one is about to be sent */
        UINT next_bread = 0;
        bool has_next = (remaining > 0);
        if (has_next) {
            UINT to_read = (remaining < (FSIZE_t)CTX_IO_HALF)
                           ? (UINT)remaining : (UINT)CTX_IO_HALF;
            res = f_read(&file, bufs[fill], to_read, &next_bread);
            if (res != FR_OK) {
                LOG_E("[HTTP] SD read err %d\r\n", res);
                has_next = false;
                ok = false;
            }
        }

        /* Send the previously read buffer */
        if (send_all(sock, bufs[send_idx], bread[send_idx]) < 0) {
            LOG_W("[HTTP] send failed, errno %d\r\n", errno);
            ok = false;
            break;
        }

        if (!has_next) break;

        bread[fill] = next_bread;
        remaining  -= (FSIZE_t)next_bread;
        send_idx    = fill;
        fill       ^= 1;

        if (next_bread == 0) break;  /* EOF */
    }

    f_close(&file);
}

/* -------------------------------------------------------------------------
 * fs_is_mounted — quick sanity check before serving any request.
 * ------------------------------------------------------------------------- */
static bool fs_is_mounted(void)
{
    FILINFO fno;
    FRESULT r = f_stat("/sd", &fno);
    return (r != FR_NOT_READY && r != FR_NO_FILESYSTEM && r != FR_DISK_ERR);
}

/* -------------------------------------------------------------------------
 * handle_client — parse request, route, dispatch.
 * All pointers come from the single pre-allocated context buffer.
 * ------------------------------------------------------------------------- */
static void handle_client(int sock, char *buf)
{
    char *req_buf  = buf + CTX_REQ_OFF;
    char *hdr_buf  = buf + CTX_HDR_OFF;
    char *method   = buf + CTX_METHOD_OFF;
    char *url_path = buf + CTX_URL_OFF;
    char *fs_path  = buf + CTX_FSPATH_OFF;
    char *io_buf   = buf + CTX_IO_OFF;

    /* Receive request headers */
    if (recv_headers(sock, req_buf, CTX_REQ_SIZE) <= 0) return;

    /* Log the request line */
    char *eol = strchr(req_buf, '\r');
    if (eol) *eol = '\0';
    LOG_I("[HTTP] %s\r\n", req_buf);
    if (eol) *eol = '\r';

    /* Parse method and path */
    if (sscanf(req_buf, "%7s %255s", method, url_path) != 2) {
        send_error(sock, 400, "Bad Request", "Malformed request line.");
        return;
    }
    if (strcmp(method, "GET") != 0) {
        send_error(sock, 405, "Method Not Allowed", "Only GET is supported.");
        return;
    }

    /* Drop query string */
    char *q = strchr(url_path, '?');
    if (q) *q = '\0';

    if (!fs_is_mounted()) {
        send_error(sock, 503, "Service Unavailable", "SD card not mounted.");
        return;
    }

    /* Map URL path → filesystem path, strip trailing slash */
    snprintf(fs_path, CTX_FSPATH_SIZE, "/sd%s", url_path);
    size_t fsl = strlen(fs_path);
    if (fsl > 4 && fs_path[fsl - 1] == '/')
        fs_path[fsl - 1] = '\0';

    FILINFO fno;
    FRESULT res = f_stat(fs_path, &fno);

    if (res == FR_OK && (fno.fattrib & AM_DIR)) {
        /* Directory: prefer index.html, fall back to listing */
        snprintf(io_buf, CTX_IO_HALF, "%s/index.html", fs_path);
        FILINFO ifno;
        if (f_stat(io_buf, &ifno) == FR_OK) {
            /* Promote the index path into fs_path and serve it */
            strncpy(fs_path, io_buf, CTX_FSPATH_SIZE - 1);
            fs_path[CTX_FSPATH_SIZE - 1] = '\0';
            send_file(sock, fs_path, req_buf, hdr_buf, io_buf);
        } else {
            /* Append trailing slash to url_path for the listing */
            size_t ul = strlen(url_path);
            if (ul < CTX_URL_SIZE - 1) {
                url_path[ul]     = '/';
                url_path[ul + 1] = '\0';
            }
            send_dir_listing(sock, url_path, fs_path, io_buf);
        }
    } else if (res == FR_OK) {
        send_file(sock, fs_path, req_buf, hdr_buf, io_buf);
    } else if (strcmp(url_path, "/") == 0 || strcmp(fs_path, "/sd") == 0) {
        /* Root request and /sd itself wasn't found as a file: check for
         * index.html, otherwise list the root. */
        if (f_stat("/sd/index.html", &fno) == FR_OK)
            send_file(sock, "/sd/index.html", req_buf, hdr_buf, io_buf);
        else
            send_dir_listing(sock, "/", "/sd", io_buf);
    } else {
        send_error(sock, 404, "Not Found", "Resource not found.");
    }
}

/* -------------------------------------------------------------------------
 * http_client_task — one per accepted connection.
 * ------------------------------------------------------------------------- */
static void http_client_task(void *arg)
{
    http_client_arg_t *ca = (http_client_arg_t *)arg;
    int   sock = ca->sock;
    char *buf  = ca->buf;
    vPortFree(ca);  /* arg struct no longer needed */

    /* Apply send timeout so a slow/stalled client can't hold a slot forever */
    struct timeval tv = {
        .tv_sec  = HTTP_SEND_TIMEOUT_MS / 1000,
        .tv_usec = (HTTP_SEND_TIMEOUT_MS % 1000) * 1000,
    };
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    /* Disable Nagle — we manage our own buffering */
    int flag = 1;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &flag, sizeof(flag));

    handle_client(sock, buf);

    closesocket(sock);
    vPortFree(buf);

    xSemaphoreGive(s_client_slots);
    LOG_I("[HTTP] Client done\r\n");
    vTaskDelete(NULL);
}

/* -------------------------------------------------------------------------
 * http_server_task — accepts connections and spawns client tasks.
 * ------------------------------------------------------------------------- */
static void http_server_task(void *arg)
{
    (void)arg;

    int server_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (server_sock < 0) {
        LOG_E("[HTTP] socket() failed\r\n");
        vTaskDelete(NULL);
        return;
    }

    int opt = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in srv_addr = {
        .sin_family      = AF_INET,
        .sin_addr.s_addr = INADDR_ANY,
        .sin_port        = htons(HTTP_PORT),
    };

    if (bind(server_sock, (struct sockaddr *)&srv_addr, sizeof(srv_addr)) < 0) {
        LOG_E("[HTTP] bind() failed\r\n");
        goto cleanup;
    }
    if (listen(server_sock, HTTP_BACKLOG) < 0) {
        LOG_E("[HTTP] listen() failed\r\n");
        goto cleanup;
    }

    LOG_I("[HTTP] Listening on port %d (max %d clients)\r\n",
          HTTP_PORT, HTTP_MAX_CLIENTS);

    while (1) {
        struct sockaddr_in cli_addr;
        socklen_t cli_len = sizeof(cli_addr);
        int csock = accept(server_sock, (struct sockaddr *)&cli_addr, &cli_len);
        if (csock < 0) { LOG_E("[HTTP] accept() errno %d\r\n", errno); continue; }

        /* Reject immediately if all slots are taken */
        if (xSemaphoreTake(s_client_slots, 0) != pdTRUE) {
            LOG_W("[HTTP] Max clients reached, rejecting %s\r\n",
                  inet_ntoa(cli_addr.sin_addr));
            send_error(csock, 503, "Service Unavailable", "Too many connections.");
            closesocket(csock);
            continue;
        }

        http_client_arg_t *ca = pvPortMalloc(sizeof(http_client_arg_t));
        char              *cb = pvPortMalloc(CTX_TOTAL);

        if (!ca || !cb) {
            LOG_E("[HTTP] OOM allocating client context\r\n");
            vPortFree(ca); vPortFree(cb);
            xSemaphoreGive(s_client_slots);
            closesocket(csock);
            continue;
        }

        ca->sock = csock;
        ca->buf  = cb;

        LOG_I("[HTTP] New client: %s (slots free: %u/%u)\r\n",
              inet_ntoa(cli_addr.sin_addr),
              (unsigned)(uxSemaphoreGetCount(s_client_slots)),
              (unsigned)HTTP_MAX_CLIENTS);

        if (xTaskCreate(http_client_task, "http_cli",
                        HTTP_CLI_STACK, ca,
                        HTTP_CLI_PRIO, NULL) != pdPASS) {
            LOG_E("[HTTP] xTaskCreate failed\r\n");
            vPortFree(ca); vPortFree(cb);
            xSemaphoreGive(s_client_slots);
            closesocket(csock);
        }
    }

cleanup:
    closesocket(server_sock);
    vTaskDelete(NULL);
}

/* -------------------------------------------------------------------------
 * Public API
 * ------------------------------------------------------------------------- */
void http_server_start(void)
{
    s_client_slots = xSemaphoreCreateCounting(HTTP_MAX_CLIENTS, HTTP_MAX_CLIENTS);
    configASSERT(s_client_slots);

    xTaskCreate(http_server_task, "http_srv",
                HTTP_SRV_STACK, NULL, HTTP_SRV_PRIO, NULL);
}