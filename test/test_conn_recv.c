#define _POSIX_C_SOURCE 200809L

#include "test_conn_recv.h"

#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* 接收缓冲区：所有“读一行、读 bulk”都从这里取   bulk:指代批量快，大批数据传输*/
#define RXBUF_CAP (256 * 1024)

static char   g_rxbuf[RXBUF_CAP];
static size_t g_rxlen = 0;
static size_t g_rxoff = 0;

/* 保证缓冲区里至少有 need 字节可读，不够就 recv */
static int rx_ensure(int fd, size_t need)
{
    while (g_rxlen - g_rxoff < need) {
        if (g_rxoff > 0) {
            memmove(g_rxbuf, g_rxbuf + g_rxoff, g_rxlen - g_rxoff);
            g_rxlen -= g_rxoff;
            g_rxoff  = 0;
        }
        if (g_rxlen >= RXBUF_CAP) return -1;

        ssize_t r = recv(fd, g_rxbuf + g_rxlen, RXBUF_CAP - g_rxlen, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) return -1;
        g_rxlen += (size_t)r;
    }
    return 0;
}

/* 读一行，找到 '\n' 为止；返回值指向内部缓冲区 */
static int rx_read_line(int fd, char **out, size_t *outlen)
{
    for (;;) {
        size_t avail = g_rxlen - g_rxoff;
        char  *nl    = memchr(g_rxbuf + g_rxoff, '\n', avail);

        if (nl != NULL) {
            size_t n = (size_t)(nl - (g_rxbuf + g_rxoff));
            if (n > 0 && g_rxbuf[g_rxoff + n - 1] == '\r') n--;

            *out    = g_rxbuf + g_rxoff;
            *outlen = n;
            g_rxoff += (size_t)(nl - (g_rxbuf + g_rxoff)) + 1;
            return 0;
        }
        if (rx_ensure(fd, avail + 1) != 0) return -1;
    }
}

static int rx_copy_out(char *data, size_t datasz, const char *s, size_t n)
{
    if (n > datasz - 1) return -1;
    memcpy(data, s, n);
    data[n] = '\0';
    return 0;
}

static int rx_parse_dec(const char *s, size_t n)
{
    int v = 0;
    if (n == 0 || n > 10) return -1;

    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10 + (s[i] - '0');
    }
    return v;
}

int test_connect(const char *ip, int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    struct timeval tv = { 5, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port   = htons((uint16_t)port);

    if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int test_send_all(int fd, const void *buf, size_t len)
{
    size_t off = 0;

    while (off < len) {
        ssize_t n = send(fd, (const char *)buf + off, len - off, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

int test_read_reply(int fd, reply_kind_t *kind,
                    char *data, size_t datasz, size_t *datalen)
{
    char  *line = NULL;
    size_t len  = 0;

    if (rx_read_line(fd, &line, &len) != 0) return -1;
    if (len == 0) return -1;

    char        first = line[0];
    const char *body  = line + 1;
    size_t      blen  = len - 1;

    if (first == '+') {
        *kind = REPLY_STATUS;
        *datalen = blen;
        return rx_copy_out(data, datasz, body, blen);
    }
    if (first == '-') {
        *kind = REPLY_ERROR;
        *datalen = blen;
        return rx_copy_out(data, datasz, body, blen);
    }
    if (first == ':') {
        *kind = REPLY_INT;
        *datalen = blen;
        return rx_copy_out(data, datasz, body, blen);
    }

    if (first == '$') {
        int v = rx_parse_dec(body, blen);
        if (v < 0) {
            *kind = REPLY_NIL;
            *datalen = 0;
            return 0;
        }

        if (rx_ensure(fd, (size_t)v + 2) != 0) return -1;
        if (g_rxbuf[g_rxoff + v] != '\r' || g_rxbuf[g_rxoff + v + 1] != '\n')
            return -1;
        if ((size_t)v > datasz - 1) return -1;

        memcpy(data, g_rxbuf + g_rxoff, (size_t)v);
        data[v] = '\0';

        *datalen = (size_t)v;
        *kind    = REPLY_BULK;
        g_rxoff += (size_t)v + 2;
        return 0;
    }

    return -1;
}