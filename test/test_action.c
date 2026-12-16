#define _POSIX_C_SOURCE 200809L

#include "test_action.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

/* ================= 配置 ================= */

int test_load_conf(kvconf_t *c, const char **used)
{
    static const char *const cands[] = {
        "config.json", "../config.json", "../../config.json"
    };

    kvconf_default(c);
    *used = NULL;

    for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
        if (access(cands[i], R_OK) == 0) {
            if (kvconf_load(cands[i], c) != 0) return -1;
            *used = cands[i];
            return 0;
        }
    }
    return 0;
}

const char *test_node_ip(const kvconf_node_t *n)
{
    if (strcmp(n->listen_ip, "0.0.0.0") != 0)
        return n->listen_ip;
    return n->address;
}

/* ================= 时间与统计 ================= */

double test_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void test_report_stat(const char *tag, size_t ops, int fail, double elapsed)
{
    double rps = (elapsed > 0.0) ? (double)ops / elapsed : 0.0;

    printf("[%s] %s ops=%zu elapsed_s=%.3f rps=%.0f fail=%d\n",
           (fail == 0) ? "PASS" : "FAIL",
           tag, ops, elapsed, rps, fail);
}

/* ================= 命令帧拼接 ================= */
/* 这一组函数只做一件事：把一条命令写成协议规定的字节，不发网络。 */

static int frame_append_bytes(char *buf, size_t bufsz, size_t *off,
                              const char *s, size_t n)
{
    if (*off > bufsz || n > bufsz - *off) return -1;
    memcpy(buf + *off, s, n);
    *off += n;
    return 0;
}

static int frame_append_arg(char *buf, size_t bufsz, size_t *off,
                            const char *s, size_t n)
{
    char head[32];
    int  hn = snprintf(head, sizeof(head), "$%zu\r\n", n);
    if (hn <= 0 || (size_t)hn >= sizeof(head)) return -1;

    if (frame_append_bytes(buf, bufsz, off, head, (size_t)hn) != 0) return -1;
    if (frame_append_bytes(buf, bufsz, off, s, n) != 0) return -1;
    return frame_append_bytes(buf, bufsz, off, "\r\n", 2);
}

static int frame_set(char *buf, size_t bufsz,
                     const char *key, size_t klen,
                     const char *val, size_t vlen)
{
    size_t off = 0;

    if (frame_append_bytes(buf, bufsz, &off, "*3\r\n", 4) != 0) return -1;
    if (frame_append_arg(buf, bufsz, &off, "SET", 3) != 0)   return -1;
    if (frame_append_arg(buf, bufsz, &off, key, klen) != 0)  return -1;
    if (frame_append_arg(buf, bufsz, &off, val, vlen) != 0)  return -1;
    return (int)off;
}

static int frame_get(char *buf, size_t bufsz, const char *key, size_t klen)
{
    size_t off = 0;

    if (frame_append_bytes(buf, bufsz, &off, "*2\r\n", 4) != 0) return -1;
    if (frame_append_arg(buf, bufsz, &off, "GET", 3) != 0)   return -1;
    if (frame_append_arg(buf, bufsz, &off, key, klen) != 0)  return -1;
    return (int)off;
}

static int frame_del(char *buf, size_t bufsz, const char *key, size_t klen)
{
    size_t off = 0;

    if (frame_append_bytes(buf, bufsz, &off, "*2\r\n", 4) != 0) return -1;
    if (frame_append_arg(buf, bufsz, &off, "DEL", 3) != 0)   return -1;
    if (frame_append_arg(buf, bufsz, &off, key, klen) != 0)  return -1;
    return (int)off;
}

static int frame_exist(char *buf, size_t bufsz, const char *key, size_t klen)
{
    size_t off = 0;

    if (frame_append_bytes(buf, bufsz, &off, "*2\r\n", 4) != 0) return -1;
    if (frame_append_arg(buf, bufsz, &off, "EXIST", 5) != 0) return -1;
    if (frame_append_arg(buf, bufsz, &off, key, klen) != 0)  return -1;
    return (int)off;
}

static int frame_cmd(char *buf, size_t bufsz, const char *cmd)
{
    size_t off = 0;
    size_t n   = strlen(cmd);

    if (frame_append_bytes(buf, bufsz, &off, "*1\r\n", 4) != 0) return -1;
    if (frame_append_arg(buf, bufsz, &off, cmd, n) != 0)     return -1;
    return (int)off;
}

/* ================= 批量发送缓冲 ================= */

/* 单线程测试程序使用全局发送缓冲；最后一条命令可能让总量略超过
   TEST_BATCH_MAX_BYTES，所以额外预留了一个最大 value 的空间。 */
static char g_txbuf[TEST_BATCH_MAX_BYTES + TEST_VAL_MAX + 4096];

/* 发送一个批次，并读回 count 条应答；每一条必须是 +OK */
static int send_expect_ok(int fd, const char *buf, size_t len, int count)
{
    if (test_send_all(fd, buf, len) != 0) return -1;

    for (int i = 0; i < count; i++) {
        reply_kind_t kind;
        char data[128];
        size_t dlen;

        if (test_read_reply(fd, &kind, data, sizeof(data), &dlen) != 0)
            return -1;
        if (kind != REPLY_STATUS || dlen != 2 || memcmp(data, "OK", 2) != 0)
            return -1;
    }
    return 0;
}

/* ================= 批量测试动作 ================= */

int test_set_range_batched(int fd, int start, int count)
{
    char   key[TEST_KEY_MAX];
    char   val[TEST_VAL_MAX];
    size_t klen, vlen;
    int    i = start;
    int    end = start + count;

    while (i < end) {
        size_t off = 0;
        int    n   = 0;

        while (i < end && n < TEST_BATCH_MAX_OPS && off < TEST_BATCH_MAX_BYTES) {
            test_data_build_case(i, key, &klen, val, &vlen);

            int flen = frame_set(g_txbuf + off, sizeof(g_txbuf) - off,
                                 key, klen, val, vlen);
            if (flen < 0) return -1;

            off += (size_t)flen;
            i++;
            n++;
        }

        if (send_expect_ok(fd, g_txbuf, off, n) != 0) return -1;
    }
    return 0;
}

int test_del_range_batched(int fd, int start, int count)
{
    char   key[TEST_KEY_MAX];
    size_t klen;
    int    i = start;
    int    end = start + count;

    while (i < end) {
        size_t off = 0;
        int    n   = 0;

        while (i < end && n < TEST_BATCH_MAX_OPS && off < TEST_BATCH_MAX_BYTES) {
            test_data_build_key(i, key, &klen);

            int flen = frame_del(g_txbuf + off, sizeof(g_txbuf) - off,
                                 key, klen);
            if (flen < 0) return -1;

            off += (size_t)flen;
            i++;
            n++;
        }

        if (send_expect_ok(fd, g_txbuf, off, n) != 0) return -1;
    }
    return 0;
}

int test_verify_present_batched(int fd, int start, int count)
{
    char   key[TEST_KEY_MAX];
    char   want[TEST_VAL_MAX];
    char   got[TEST_VAL_MAX];
    size_t klen, wlen, glen;
    int    fail = 0, printed = 0;
    int    i = start;
    int    end = start + count;

    while (i < end) {
        size_t off  = 0;
        int    n    = 0;
        int    base = i;

        while (i < end && n < TEST_BATCH_MAX_OPS && off < TEST_BATCH_MAX_BYTES) {
            test_data_build_case(i, key, &klen, want, &wlen);

            int flen = frame_get(g_txbuf + off, sizeof(g_txbuf) - off,
                                 key, klen);
            if (flen < 0) return -1;

            off += (size_t)flen;
            i++;
            n++;
        }

        if (test_send_all(fd, g_txbuf, off) != 0) return -1;

        for (int j = 0; j < n; j++) {
            int idx = base + j;
            test_data_build_case(idx, key, &klen, want, &wlen);

            reply_kind_t kind;
            if (test_read_reply(fd, &kind, got, sizeof(got), &glen) != 0)
                return -1;

            if (kind == REPLY_NIL) {
                fail++;
                if (printed++ < 10)
                    printf("[FAIL] key=%.*s 不存在\n", (int)klen, key);
            } else if (kind != REPLY_BULK) {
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

int test_verify_absent_batched(int fd, int start, int count)
{
    char   key[TEST_KEY_MAX];
    size_t klen;
    int    fail = 0, printed = 0;
    int    i = start;
    int    end = start + count;

    while (i < end) {
        size_t off  = 0;
        int    n    = 0;
        int    base = i;

        while (i < end && n < TEST_BATCH_MAX_OPS && off < TEST_BATCH_MAX_BYTES) {
            test_data_build_key(i, key, &klen);

            int flen = frame_exist(g_txbuf + off, sizeof(g_txbuf) - off,
                                   key, klen);
            if (flen < 0) return -1;

            off += (size_t)flen;
            i++;
            n++;
        }

        if (test_send_all(fd, g_txbuf, off) != 0) return -1;

        for (int j = 0; j < n; j++) {
            int idx = base + j;
            test_data_build_key(idx, key, &klen);

            reply_kind_t kind;
            char got[16];
            size_t dlen;

            if (test_read_reply(fd, &kind, got, sizeof(got), &dlen) != 0)
                return -1;

            if (kind == REPLY_INT && dlen == 1 && got[0] == '0')
                continue;

            fail++;
            if (printed++ < 10) {
                if (kind != REPLY_INT)
                    printf("[FAIL] key=%.*s 应答类型异常\n",
                           (int)klen, key);
                else
                    printf("[FAIL] key=%.*s 期望 :0，实际 :%.*s\n",
                           (int)klen, key, (int)dlen, got);
            }
        }
    }
    return fail;
}

/* ================= 单条测试动作 ================= */

int test_put_sentinel(int fd, const char *name)
{
    size_t nlen = strlen(name);

    int flen = frame_set(g_txbuf, sizeof(g_txbuf),
                         name, nlen, "done", 4);
    if (flen < 0) return -1;

    return send_expect_ok(fd, g_txbuf, (size_t)flen, 1);
}

int test_save(int fd)
{
    char   data[64];
    size_t dlen;
    reply_kind_t kind;

    int flen = frame_cmd(g_txbuf, sizeof(g_txbuf), "SAVE");
    if (flen < 0) return -1;
    if (test_send_all(fd, g_txbuf, (size_t)flen) != 0) return -1;

    if (test_read_reply(fd, &kind, data, sizeof(data), &dlen) != 0)
        return -1;

    if (kind == REPLY_STATUS) {
        printf("[PASS] SAVE 成功\n");
        return 0;
    }
    if (kind == REPLY_ERROR) {
        printf("[WARN] SAVE 被拒绝（%.*s）：当前是增量模式，数据已在 AOF 里\n",
               (int)dlen, data);
        return 0;
    }

    printf("[FAIL] SAVE 应答类型异常\n");
    return -1;
}

int test_wait_sentinel(int fd, const char *name, int retries, int interval_ms)
{
    char   frame[128];
    char   data[64];
    size_t klen = strlen(name);

    for (int r = 0; r < retries; r++) {
        int flen = frame_get(frame, sizeof(frame), name, klen);
        if (flen < 0) return -1;
        if (test_send_all(fd, frame, (size_t)flen) != 0) return -1;

        reply_kind_t kind;
        size_t dlen;
        if (test_read_reply(fd, &kind, data, sizeof(data), &dlen) != 0)
            return -1;

        if (kind == REPLY_BULK) return 0;
        if (kind != REPLY_NIL) return -1;

        struct timespec ts;
        ts.tv_sec  = interval_ms / 1000;
        ts.tv_nsec = (long)(interval_ms % 1000) * 1000000L;
        nanosleep(&ts, NULL);
    }
    return -1;
}

int test_exists(int fd, const char *key)
{
    char   data[16];
    size_t dlen;
    reply_kind_t kind;
    size_t klen = strlen(key);

    int flen = frame_exist(g_txbuf, sizeof(g_txbuf), key, klen);
    if (flen < 0) return -1;
    if (test_send_all(fd, g_txbuf, (size_t)flen) != 0) return -1;

    if (test_read_reply(fd, &kind, data, sizeof(data), &dlen) != 0)
        return -1;

    if (kind != REPLY_INT || dlen != 1) return -1;
    if (data[0] == '1') return 1;
    if (data[0] == '0') return 0;
    return -1;
}