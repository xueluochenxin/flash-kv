#ifndef COMMON_H
#define COMMON_H

#include <stddef.h>
#include "kv_conf.h"

/* ── 规模与上限 ── */
#define KV_KEY_MAX        64
#define KV_VAL_MAX        (64 * 1024)      /* 要装得下 32KB 文章 */
#define KV_WINDOW_N       1024             /* 每批最多条数 */
#define KV_WINDOW_BYTES   (1024 * 1024)    /* 每批最多字节数 */

/* ── 测试规模与哨兵：四个 testcase 共用，改这里一起变 ── */
#define KV_N_FILL     100000               /* testcase1 插多少 */
#define KV_N_MORE     50000                /* testcase3 再插多少 */
#define KV_N_TOTAL    (KV_N_FILL + KV_N_MORE)   /* testcase4 验多少 */

#define KV_SENTINEL1  "zzz_sentinel"       /* 全量同步完成的标记 */
#define KV_SENTINEL2  "zzz_sentinel2"      /* 增量同步追上的标记 */

/* ── 应答类型 ── */
typedef enum {
    REPLY_STATUS,   /* +   */
    REPLY_ERROR,    /* -   */
    REPLY_BULK,     /* $   */
    REPLY_NIL,      /* $-1 */
    REPLY_INT       /* :   */
} reply_kind_t;

/* ── 连接 / 发送 ── */
int  kv_connect(const char *ip, int port);   /* 内含 5 秒收发超时 */
int  kv_send_all(int fd, const void *buf, size_t len);

/* ── 组帧：返回帧字节数，失败 -1 ── */
int  kv_build_set(char *buf, size_t bufsz,
                  const char *key, size_t klen,
                  const char *val, size_t vlen);
int  kv_build_get(char *buf, size_t bufsz, const char *key, size_t klen);
int  kv_build_simple(char *buf, size_t bufsz, const char *cmd);

/* ── 读一条应答：0 成功，-1 通信错 ── */
int  kv_read_reply(int fd, reply_kind_t *kind,
                   char *data, size_t datasz, size_t *datalen);

/* ── 测试数据 ── */
void kv_init_articles(void);          /* main 开头调一次 */
void kv_build_case(int i, char *key, size_t *klen, char *val, size_t *vlen);

/* ── 配置 ── */
/* 按 ./ → ../ → ../../ 找 config.json。0 成功（*used 是实际路径，找不到为 NULL） */
int         kv_load_conf(kvconf_t *c, const char **used);
/* 该连哪个 IP：绑定的是 0.0.0.0 就用 address，否则用 listen_ip */
const char *kv_node_ip(const kvconf_node_t *n);

/* ── 高层动作 ── */
int  kv_fill_range(int fd, int start, int n);          /* 从 start 插 n 条 */
int  kv_put_sentinel(int fd, const char *name);        /* SET <name> done */
int  kv_save(int fd);                                  /* 发 SAVE；-INVALID 只 WARN */
int  kv_wait_sentinel(int fd, const char *name, int retries, int interval_ms);
int  kv_verify_all(int fd, int n);                     /* 失败条数；-1 通信错 */
double kv_timestamp(void);

#endif /* COMMON_H */