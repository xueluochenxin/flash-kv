#include "kvbuf.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <stdint.h> 
/* ── 应答缓冲的上界：见过的最大命令长度 ── */
static size_t g_max_cmd_len = 256;
static kv_aof_fn g_aof_hook = NULL; // kvbuf.c不负责写，文件路径等都保存在flash_kvstore里面。这里只负责通知，所以叫钩子
static kvbuf g_argbuf;

void kv_note_cmd_len(size_t len)
{
    if (len + 64 > g_max_cmd_len)
        g_max_cmd_len = len + 64;
}

size_t kv_max_cmd_len(void) 
{ return g_max_cmd_len; }

void kv_set_aof_hook(kv_aof_fn fn)
{
    g_aof_hook = fn;
}
static kv_applied_fn g_applied_hook = NULL;
/* 应用后钩子：本地执行完之后才调 */
void kv_set_applied_hook(kv_applied_fn fn)
{
    g_applied_hook = fn;
}
void kvbuf_init(kvbuf *b)
{
    b->cap = 0;
    b->len = 0;
    b->p = NULL;
}
void kvbuf_destroy(kvbuf *b)
{
    free(b->p);
    b->p = NULL;
    b->len = 0;
    b->cap = 0;
}
void kvbuf_reset(kvbuf *b) // 清空
{
    b->len = 0;
}
int kvbuf_reserve(kvbuf *b, size_t need) // return 0成功，-1失败
{
    if (need <= b->cap)
        return 0;

    size_t ncap = b->cap ? b->cap * 2 : KV_BUF_MIN_CAP;
    if (ncap < need) /* 要得比"翻倍"还多，就直接按需给 */
        ncap = need;

    char *np = realloc(b->p, ncap);
    if (np == NULL) /* 失败：b->p 原样保留，数据还在 */
        return -1;

    b->p = np;
    b->cap = ncap;
    return 0;
}
int kvbuf_append(kvbuf *b, const char *data, size_t n)
{
    if (n == 0)
        return 0;

    if (b->len + n < b->len) /* len+n 溢出，说明要的字节数超过 size_t */
        return -1;

    if (kvbuf_reserve(b, b->len + n) != 0)
        return -1;

    memcpy(b->p + b->len, data, n);
    b->len += n;
    return 0;
}
/*
 * 解析"一行十进制数 + \r\n"。
 *   返回 0 → 成功，*out 是值，*next 是 '\r\n' 之后的偏移
 *   返回 1 → 数据不够，等下次 recv
 *   返回 -1 → 格式错（非数字、位数超 10、不是 \r\n 结尾）
 */
static int parse_decimal(const char *p, size_t avail, char marker,size_t *out, size_t *next)
{
    if (avail == 0) return 1;
    if (p[0] != marker) return -1;
    size_t i = 1, v = 0;

    while (i < avail && p[i] != '\r') {
        if (p[i] < '0' || p[i] > '9')       return -1;
        if (i >= 10)                        return -1;   /* 位数上限 */
        if (v > (SIZE_MAX - 9u) / 10u)      return -1;   /* 溢出 */
        v = v * 10u + (size_t)(p[i] - '0');
        i++;
    }

    if (i >= avail)                  return 1;   /* 还没见到 '\r' */
    if (i + 1 >= avail)              return 1;   /* 见到 '\r'，'\n' 还没来 */
    if (p[i + 1] != '\n')            return -1;  /* 不是 \r\n */

    *out  = v;
    *next = i + 2;
    return 0;
}
/*
 * 试算一帧：只读，绝不修改 base。
 *   返回 0 → 整帧到齐，argc / lens / offs / end 填好
 *   返回 1 → 数据不够
 *   返回 -1 → 语法错误
 */
static int scan_frame(const char *base, size_t avail,
                      int *argc, size_t *lens, size_t *offs, size_t *end)
{
    size_t v = 0, next = 0;
    int rc = parse_decimal(base, avail, '*',&v, &next);

    if (rc != 0) return rc;
    if (v < 1 || v > (size_t)KV_MAX_ARG) return -1;

    int    n   = (int)v;
    size_t pos = next;

    for (int i = 0; i < n; i++) {
        if (pos >= avail) return 1;

        rc = parse_decimal(base + pos, avail - pos,'$', &v, &next);
        if (rc != 0) return rc;
        if (v > (size_t)KV_MAX_ARG_LEN) return -1;

        size_t dstart = pos + next;
        size_t dend   = dstart + v;

        if (dend < dstart)      return -1;   /* 加法溢出 */
        if (dend + 2 < dend)    return -1;
        if (dend + 2 > avail)   return 1;    /* 数据或帧尾还没到齐 */

        if (base[dend] != '\r' || base[dend + 1] != '\n') return -1;

        lens[i] = v;
        offs[i] = dstart;

        pos = dend + 2;
        if (pos > (size_t)KV_MAX_FRAME_LEN) return -1;   /* 单帧超限，早拒 */
    }

    *argc = n;
    *end  = pos;
    return 0;
}
static int is_write_cmd(const char *name, size_t len)//判断是不是写，只有修改才进入aof
{
    if (len != 3) return 0;

    return memcmp(name, "SET", 3) == 0
        || memcmp(name, "MOD", 3) == 0
        || memcmp(name, "DEL", 3) == 0;
}
int kvbuf_process(kvbuf *rbuf, kvbuf *sbuf, kv_handler_fn handler, int conn_fd)
{
    size_t start = 0;

    while (rbuf->len > start) {
        const char *base  = rbuf->p + start;
        size_t      avail = rbuf->len - start;

        int    argc = 0;
        size_t lens[KV_MAX_ARG];
        size_t offs[KV_MAX_ARG];
        size_t fend = 0;

        int rc = scan_frame(base, avail, &argc, lens, offs, &fend);

        if (rc == 1) break;        /* 半帧：等下次 recv，start 不动 */
        if (rc < 0)  return -1;    /* 帧坏了：断连接 */

        /* 这一帧是不是写命令：WAL 钩子和应用后钩子共用这一次判断 */
        int is_write = is_write_cmd(base + offs[0], lens[0]);

        /*  WAL：执行之前写，保证崩溃后能重放（不 yield） */
        if (g_aof_hook != NULL && is_write)
            g_aof_hook(base, fend);

        /*  参数拷进工作缓冲，逐个 '\0' 结尾（rbuf 保持只读） */
        size_t need = 0;
        for (int i = 0; i < argc; i++)
            need += lens[i] + 1;

        if (kvbuf_reserve(&g_argbuf, need) != 0) return -1;

        char  *argv[KV_MAX_ARG];
        size_t argvlen[KV_MAX_ARG];
        size_t w = 0;

        for (int i = 0; i < argc; i++) {
            argv[i] = g_argbuf.p + w;
            memcpy(g_argbuf.p + w, base + offs[i], lens[i]);
            g_argbuf.p[w + lens[i]] = '\0';
            argvlen[i] = lens[i];
            w += lens[i] + 1;
        }

        /*  更新应答上界 */
        kv_note_cmd_len(fend);

        /*  预留应答空间 */
        if (kvbuf_reserve(sbuf, sbuf->len + g_max_cmd_len) != 0) return -1;

        /*  交给上层 */
        int num = handler(argc, argv, argvlen, sbuf->p + sbuf->len, conn_fd);
        if (num < 0) return -1;
       if (g_applied_hook != NULL && is_write)
            g_applied_hook(base, fend);
        sbuf->len += (size_t)num;
        start     += fend;
    }

    if (start > 0) {
        memmove(rbuf->p, rbuf->p + start, rbuf->len - start);
        rbuf->len -= start;
    }
    return 0;
}