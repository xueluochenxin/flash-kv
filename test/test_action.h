#ifndef TEST_ACTION_H
#define TEST_ACTION_H

#include <stddef.h>
#include "kv_conf.h"
#include "test_conn_recv.h"
#include "test_data.h"

/* 批量发送窗口：每个窗口不超过 1024 条命令，也不超过 1MB。
   test_set/del/verify_*_batched 都是“先把整批帧拼好，再 send 一次，
   最后读回同样数量的应答”，不是一条命令一次 send。 */
#define TEST_BATCH_MAX_OPS      1024
#define TEST_BATCH_MAX_BYTES    (1024u * 1024u)

/* 配置读取 */
int         test_load_conf(kvconf_t *c, const char **used);
const char *test_node_ip(const kvconf_node_t *n);

/* 时间与结果统计 */
double test_now(void);
void   test_report_stat(const char *tag, size_t ops, int fail, double elapsed);

/* 批量动作：返回 0 表示全部成功，-1 表示通信/应答错误 */
int test_set_range_batched(int fd, int start, int count);
int test_del_range_batched(int fd, int start, int count);

/* 批量校验：返回不匹配条数，-1 表示通信错误 */
int test_verify_present_batched(int fd, int start, int count);
int test_verify_absent_batched(int fd, int start, int count);

/* 单条动作：一次只发一条命令，立即等一条应答 */
int test_put_sentinel(int fd, const char *name);
int test_save(int fd);
int test_wait_sentinel(int fd, const char *name, int retries, int interval_ms);
int test_exists(int fd, const char *key);   /* 1 存在，0 不存在，-1 出错 */

#endif /* TEST_ACTION_H */