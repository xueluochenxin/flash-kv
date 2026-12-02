#define _POSIX_C_SOURCE 200809L

#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <stdint.h>
#include <sys/time.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

/* ══════════════ 连接 ══════════════ */

int kv_connect(const char *ip, int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;

    /* 收发超时：服务端卡死时客户端不能永远等 */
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

int kv_send_all(int fd, const void *buf, size_t len)
{
    size_t off = 0;

    while (off < len) {
        ssize_t n = send(fd, (const char *)buf + off, len - off, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;                 /* send 可能只发一部分，必须循环 */
    }
    return 0;
}

/* ══════════════ 接收缓冲 ══════════════
 *
 * 为什么需要缓冲：TCP 是字节流，一次 recv 可能只给你"半条应答"，
 * 也可能一次塞给你"一条半"。所以必须自己攒，攒够一条再解析。
 *
 * 每个 testcase 进程只连一条连接，所以用静态缓冲是安全的。
 */
#define RBUF_CAP (256 * 1024)

static char   g_rbuf[RBUF_CAP];
static size_t g_rlen = 0;    /* 已缓冲的有效字节数 */
static size_t g_roff = 0;    /* 已经消费到哪个位置 */

/* 保证至少有 n 字节可读；不够就 recv 补 */
static int ensure(int fd, size_t n)
{
    while (g_rlen - g_roff < n) {
        if (g_roff > 0) {                 /* 先把已消费的挪走，腾出空间 */
            memmove(g_rbuf, g_rbuf + g_roff, g_rlen - g_roff);
            g_rlen -= g_roff;
            g_roff  = 0;
        }
        if (g_rlen >= RBUF_CAP)
            return -1;                    /* 单条应答超过缓冲上限 */

        ssize_t r = recv(fd, g_rbuf + g_rlen, RBUF_CAP - g_rlen, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) return -1;            /* 对端关闭 */
        g_rlen += (size_t)r;
    }
    return 0;
}

/* 读一行（到 \r\n 为止）。*out 指向行内容（不含 \r\n），*outlen 是长度 */
static int read_line(int fd, char **out, size_t *outlen)
{
    for (;;) {
        size_t avail = g_rlen - g_roff;
        char  *nl    = memchr(g_rbuf + g_roff, '\n', avail);

        if (nl != NULL) {
            size_t n = (size_t)(nl - (g_rbuf + g_roff));   /* 到 '\n' 的距离 */

            if (n > 0 && g_rbuf[g_roff + n - 1] == '\r')
                n--;                                        /* 去掉 '\r' */

            *out    = g_rbuf + g_roff;
            *outlen = n;
            g_roff += (size_t)(nl - (g_rbuf + g_roff)) + 1; /* 跳过 '\n' */
            return 0;
        }
        if (ensure(fd, avail + 1) != 0)     /* 没找到行尾，再要一个字节 */
            return -1;
    }
}

/* 把一段字节拷进调用方缓冲并补 '\0' */
static int copy_out(char *data, size_t datasz, const char *s, size_t n)
{
    if (n > datasz - 1)
        return -1;
    memcpy(data, s, n);
    data[n] = '\0';
    return 0;
}

/* 解析十进制数（这段内存不保证以 '\0' 结尾，所以自己解析） */
static int parse_dec(const char *s, size_t n)
{
    int v = 0;

    if (n == 0 || n > 10) return -1;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10 + (s[i] - '0');
    }
    return v;
}

int kv_read_reply(int fd, reply_kind_t *kind,
                  char *data, size_t datasz, size_t *datalen)
{
    char  *line = NULL;
    size_t len  = 0;

    if (read_line(fd, &line, &len) != 0) return -1;
    if (len == 0) return -1;                 /* 空行：协议错乱 */

    char        first = line[0];
    const char *body  = line + 1;
    size_t      blen  = len - 1;

    /* ── 三种"一行就结束"的应答 ── */
    if (first == '+') { *kind = REPLY_STATUS; *datalen = blen;
                        return copy_out(data, datasz, body, blen); }
    if (first == '-') { *kind = REPLY_ERROR;  *datalen = blen;
                        return copy_out(data, datasz, body, blen); }
    if (first == ':') { *kind = REPLY_INT;    *datalen = blen;
                        return copy_out(data, datasz, body, blen); }

    /* ── $：后面跟"长度 + 原始字节"，必须按长度读 ── */
    if (first == '$') {
        int v = parse_dec(body, blen);
        if (v < 0) { *kind = REPLY_NIL; *datalen = 0; return 0; }   /* $-1 */

        /* ★ 注意：ensure 可能 memmove，所以上面的 line/body 到这里不能再用 */
        if (ensure(fd, (size_t)v + 2) != 0) return -1;

        if (g_rbuf[g_roff + v] != '\r' || g_rbuf[g_roff + v + 1] != '\n')
            return -1;                       /* 帧尾不对 */
        if ((size_t)v > datasz - 1)
            return -1;                       /* 调用方缓冲不够 */

        memcpy(data, g_rbuf + g_roff, (size_t)v);
        data[v] = '\0';
        *datalen = (size_t)v;
        *kind    = REPLY_BULK;
        g_roff  += (size_t)v + 2;            /* 跳过数据 + 帧尾 */
        return 0;
    }

    return -1;                               /* 首字节不认识 */
}

/* ══════════════ 组帧 ══════════════
 *
 *   <argc>\r\n  然后每个参数：<len>\r\n<data>\r\n
 *
 *   SET KEY VALUE 的线上字节：
 *     3\r\n
 *     3\r\nSET\r\n
 *     3\r\nKEY\r\n
 *     5\r\nVALUE\r\n
 */

static int put_bytes(char *buf, size_t bufsz, size_t *off,
                     const char *s, size_t n)
{
    if (*off + n > bufsz) return -1;
    memcpy(buf + *off, s, n);
    *off += n;
    return 0;
}

/* 追加一个参数：<len>\r\n<data>\r\n */
static int put_arg(char *buf, size_t bufsz, size_t *off,
                   const char *s, size_t n)
{
    char head[32];
    int  hn = snprintf(head, sizeof(head), "%zu\r\n", n);
    if (hn <= 0 || (size_t)hn >= sizeof(head)) return -1;

    if (put_bytes(buf, bufsz, off, head, (size_t)hn) != 0) return -1;
    if (put_bytes(buf, bufsz, off, s, n) != 0)             return -1;
    return put_bytes(buf, bufsz, off, "\r\n", 2);
}

int kv_build_set(char *buf, size_t bufsz,
                 const char *key, size_t klen,
                 const char *val, size_t vlen)
{
    size_t off = 0;

    if (put_bytes(buf, bufsz, &off, "3\r\n", 3) != 0)      return -1;  /* argc */
    if (put_arg(buf, bufsz, &off, "SET", 3) != 0)          return -1;
    if (put_arg(buf, bufsz, &off, key, klen) != 0)         return -1;
    if (put_arg(buf, bufsz, &off, val, vlen) != 0)         return -1;

    return (int)off;
}

int kv_build_get(char *buf, size_t bufsz, const char *key, size_t klen)
{
    size_t off = 0;

    if (put_bytes(buf, bufsz, &off, "2\r\n", 3) != 0)      return -1;
    if (put_arg(buf, bufsz, &off, "GET", 3) != 0)          return -1;
    if (put_arg(buf, bufsz, &off, key, klen) != 0)         return -1;

    return (int)off;
}

int kv_build_simple(char *buf, size_t bufsz, const char *cmd)
{
    size_t off = 0;
    size_t n   = strlen(cmd);

    if (put_bytes(buf, bufsz, &off, "1\r\n", 3) != 0)      return -1;
    if (put_arg(buf, bufsz, &off, cmd, n) != 0)            return -1;

    return (int)off;
}

/* ══════════════ 测试数据 ══════════════ */

/* 一段中英混排的段落，用来拼文章 */
static const char *PARA =
    "DeepSeek Harness 的 KV 存储把分帧、分词、持久化分成三层，"
    "每一层都只认长度不认分隔符。\r\n"
    "\r\n"
    "The quick brown fox jumps over the lazy dog. "
    "0123456789 !@#$%^&*()_+-=[]{}|;:'\",.<>/?`~ \r\n";

static char  *g_art_a = NULL;
static size_t g_art_a_len = 0;
static char  *g_art_b = NULL;
static size_t g_art_b_len = 0;

/* 把 PARA 重复到至少 target 字节 */
static char *make_article(size_t target, size_t *out_len)
{
    size_t plen = strlen(PARA);
    size_t n    = target / plen + 1;
    char  *p    = (char *)malloc(n * plen + 1);

    if (p == NULL) {
        fprintf(stderr, "make_article: 内存不足\n");
        exit(1);
    }
    for (size_t i = 0; i < n; i++)
        memcpy(p + i * plen, PARA, plen);

    *out_len = n * plen;
    return p;
}

void kv_init_articles(void)
{
    if (g_art_a != NULL) return;

    g_art_a = make_article(4 * 1024,  &g_art_a_len);    /* 约 4KB  */
    g_art_b = make_article(32 * 1024, &g_art_b_len);    /* 约 32KB */
}

#define SETK(s)     do { size_t _n = strlen(s); memcpy(key, s, _n); *klen = _n; } while (0)
#define SETV(s)     do { size_t _n = strlen(s); memcpy(val, s, _n); *vlen = _n; } while (0)
#define SETV2(p, n) do { memcpy(val, (p), (n)); *vlen = (n); } while (0)

void kv_build_case(int i, char *key, size_t *klen, char *val, size_t *vlen)
{
    switch (i) {
    /* ── ① 两篇文章：大 value + 多段 + CRLF ── */
    case 0:  SETK("article_a");      SETV2(g_art_a, g_art_a_len);   break;
    case 1:  SETK("article_b");      SETV2(g_art_b, g_art_b_len);   break;

    /* ── ② 特殊字符 ── */
    case 2:  SETK("my key");         SETV("v2");                    break;  /* key 含空格 */
    case 3:  SETK("k3");             SETV("hello world");           break;  /* value 含空格 */
    case 4:  SETK("k4");             SETV("line1\r\nline2");        break;  /* value 含 CRLF */
    case 5:  SETK("k5");             SETV("line1\nline2");          break;  /* value 含裸 LF */
    case 6:  SETK("中文键");          SETV("中文值");                 break;  /* UTF-8 */
    case 7:  SETK("k7");             SETV("quote\"and'apos");       break;  /* 引号 */
    case 8:  SETK("k8");             SETV("  padded  ");            break;  /* 首尾空格 */
    case 9:  SETK("  spaced key  "); SETV("v9");                    break;  /* key 首尾空格 */

    /* ── ③ 值恰好撞上协议标记（老代码在这里翻过车） ── */
    case 10: SETK("k10");            SETV("INEXIST");               break;
    case 11: SETK("k11");            SETV("+OK");                   break;

    /* ── ④ 规整数据：value 和序号绑定 ── */
    default:
        *klen = (size_t)snprintf(key, KV_KEY_MAX, "k%05d", i);
        *vlen = (size_t)snprintf(val, KV_VAL_MAX, "v%05d", i);
        break;
    }
}

void kv_build_sentinel(char *key, size_t *klen, char *val, size_t *vlen)
{
    SETK("zzz_sentinel");       /* 'z' 开头 → 字典序最大 → 遍历时最后才推 */
    SETV("done");
}

/* ══════════════ 高层动作 ══════════════ */

double kv_timestamp(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

int kv_wait_sentinel(int fd, const char *name, int retries, int interval_ms)
{
    char   key[KV_KEY_MAX];
    char   frame[128];
    char   data[64];

    size_t klen = strlen(name);
    memcpy(key, name, klen);          /* ← 原来写死 "zzz_sentinel"，现在用参数 */

    for (int r = 0; r < retries; r++) {
        int flen = kv_build_get(frame, sizeof(frame), key, klen);
        if (flen < 0) return -1;
        if (kv_send_all(fd, frame, (size_t)flen) != 0) return -1;

        reply_kind_t k;
        size_t       dl;
        if (kv_read_reply(fd, &k, data, sizeof(data), &dl) != 0) return -1;

        if (k == REPLY_BULK) return 0;    /* 到了 */
        if (k != REPLY_NIL)  return -1;   /* 状态/错误都不是预期 */

        usleep((useconds_t)interval_ms * 1000);
    }
    return -1;
}

/* 一批的发送缓冲（比窗口多留一帧的空间） */
static char g_sbuf[KV_WINDOW_BYTES + KV_VAL_MAX + 4096];

int kv_verify_all(int fd, int n)
{
    char   key[KV_KEY_MAX], want[KV_VAL_MAX], got[KV_VAL_MAX];
    size_t klen, wlen, glen;
    int    fail = 0, printed = 0;

    for (int i = 0; i < n; ) {
        size_t off  = 0;
        int    cnt  = 0;
        int    base = i;

        /* ① 拼一批 GET（条数或字节数任一超限就切批） */
        while (i < n && cnt < KV_WINDOW_N && off < KV_WINDOW_BYTES) {
            kv_build_case(i, key, &klen, want, &wlen);   /* 这里只用 key */

            int flen = kv_build_get(g_sbuf + off, sizeof(g_sbuf) - off, key, klen);
            if (flen < 0) return -1;

            off += (size_t)flen;
            i++; cnt++;
        }

        if (kv_send_all(fd, g_sbuf, off) != 0) return -1;

        /* ② 逐条读应答并比对 */
        for (int j = 0; j < cnt; j++) {
            int idx = base + j;
            kv_build_case(idx, key, &klen, want, &wlen);  /* 重新生成期望值 */

            reply_kind_t k;
            if (kv_read_reply(fd, &k, got, sizeof(got), &glen) != 0)
                return -1;

            if (k == REPLY_NIL) {
                fail++;
                if (printed++ < 10)
                    printf("[FAIL] key=%.*s 不存在\n", (int)klen, key);
            } else if (k != REPLY_BULK) {
                fail++;
                if (printed++ < 10)
                    printf("[FAIL] key=%.*s 应答类型异常\n", (int)klen, key);
            } else if (glen != wlen || memcmp(got, want, wlen) != 0) {
                fail++;
                if (printed++ < 10)
                    printf("[FAIL] key=%.*s 期望 len=%zu 实际 len=%zu\n",
                           (int)klen, key, wlen, glen);
            }
        }
    }
    return fail;
}