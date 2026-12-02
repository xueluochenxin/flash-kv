#ifndef COMMON_H
#define COMMON_H

#include <stddef.h>

/* ── 规模与上限 ── */
#define KV_KEY_MAX        64
#define KV_VAL_MAX        (64 * 1024)      /* 要装得下 32KB 文章 */
#define KV_WINDOW_N       1024             /* 每批最多条数 */
#define KV_WINDOW_BYTES   (1024 * 1024)    /* 每批最多字节数 */

/* ── 应答类型：协议里只有这 5 种开头 ── */
typedef enum {
    REPLY_STATUS,   /* +   ：+OK            */
    REPLY_ERROR,    /* -   ：-INVALID       */
    REPLY_BULK,     /* $   ：$5\r\nVALUE    */
    REPLY_NIL,      /* $-1：不存在          */
    REPLY_INT       /* :   ：:1             */
} reply_kind_t;

/* ── 连接 / 发送 ── */
int  kv_connect(const char *ip, int port);   /* 内含 5 秒收发超时 */
int  kv_send_all(int fd, const void *buf, size_t len);

/* ── 组帧：返回这一帧有多少字节，失败返回 -1 ── */
int  kv_build_set(char *buf, size_t bufsz,
                  const char *key, size_t klen,
                  const char *val, size_t vlen);
int  kv_build_get(char *buf, size_t bufsz, const char *key, size_t klen);
int  kv_build_simple(char *buf, size_t bufsz, const char *cmd);

/* ── 读一条应答：0 成功，-1 通信错 ── */
int  kv_read_reply(int fd, reply_kind_t *kind,
                   char *data, size_t datasz, size_t *datalen);

/* ── 测试数据：fill 和 verify 必须共用同一套规则 ── */
void kv_init_articles(void);          /* main 开头调一次 */
void kv_build_case(int i, char *key, size_t *klen,
                          char *val, size_t *vlen);
void kv_build_sentinel(char *key, size_t *klen, char *val, size_t *vlen);

/* ── 高层动作 ── */

int  kv_verify_all(int fd, int n);                            /* 失败条数；-1 = 通信错 */
double kv_timestamp(void);                                    /* 秒 */


/* 轮询指定哨兵 key 直到出现（REPLY_BULK）或超时。0 = 等到，-1 = 超时/通信错 */
int  kv_wait_sentinel(int fd, const char *name, int retries, int interval_ms);
#endif /* COMMON_H */