//testcase1.c:链接完毕主节点后发送10w个SET相关的命令,最后SAVE
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common.h"
#include "kv_conf.h"

/* 一批的发送缓冲：比窗口上限多留一帧的空间（文章帧很大） */
static char g_batch[KV_WINDOW_BYTES + KV_VAL_MAX + 4096];

/* ══════════════ 配置 ══════════════ */

/*
 * 按顺序找配置文件：当前目录 → 上一级 → 上两级。
 *   （二进制在 test/ 下，所以 cd test && ./testcase1 也要能找到）
 *
 * 返回 0：成功（*used 是实际路径；一个都没找到时为 NULL，此时 c 是默认值）
 * 返回 -1：找到了但解析失败
 */
static int load_config(kvconf_t *c, const char **used)
{
    static const char *const cands[] = {
        "config.json", "../config.json", "../../config.json"
    };

    kvconf_default(c);
    *used = NULL;

    for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
        if (access(cands[i], R_OK) == 0) {
            if (kvconf_load(cands[i], c) != 0)
                return -1;
            *used = cands[i];
            return 0;
        }
    }
    return 0;                       /* 没找到：用 kvconf_default 的值 */
}

/* ══════════════ SAVE ══════════════ */

/* 被拒绝（-INVALID）只警告，不算失败 —— 增量模式下 SAVE 本来就会被拒 */
static int do_save(int fd)
{
    char         frame[64];
    char         data[64];
    size_t       dl;
    reply_kind_t k;

    int flen = kv_build_simple(frame, sizeof(frame), "SAVE");
    if (flen < 0) return -1;
    if (kv_send_all(fd, frame, (size_t)flen) != 0) return -1;
    if (kv_read_reply(fd, &k, data, sizeof(data), &dl) != 0) return -1;

    if (k == REPLY_STATUS) {
        printf("[PASS] SAVE 成功\n");
        return 0;
    }
    if (k == REPLY_ERROR) {
        printf("[WARN] SAVE 被拒绝（%.*s）：当前持久化模式不允许 SAVE，已跳过\n",
               (int)dl, data);
        return 0;                      /* ★ 不退出 */
    }
    printf("[FAIL] SAVE 应答类型异常\n");
    return -1;
}

/* ══════════════ 哨兵 ══════════════ */

/* 插一条哨兵：SET <name> done */
static int put_sentinel(int fd, const char *name)
{
    char         data[64];
    size_t       dl;
    reply_kind_t k;

    size_t nlen = strlen(name);

    int flen = kv_build_set(g_batch, sizeof(g_batch), name, nlen, "done", 4);
    if (flen < 0) return -1;
    if (kv_send_all(fd, g_batch, (size_t)flen) != 0) return -1;
    if (kv_read_reply(fd, &k, data, sizeof(data), &dl) != 0) return -1;

    return (k == REPLY_STATUS) ? 0 : -1;
}

/* ══════════════ main ══════════════ */

int main(int argc, char **argv)
{
    kvconf_t    conf;
    const char *conf_path = NULL;
    const char *ip        = NULL;              /* NULL = 用配置里的 */
    const char *sentinel  = "zzz_sentinel";
    int         port      = 0;                 /* 0    = 用配置里的 */
    int         n         = 100000;
    int         start     = 0;
    int         save      = 0;

    /* ── ① 读配置 ── */
    if (load_config(&conf, &conf_path) != 0) {
        fprintf(stderr, "配置解析失败: %s\n", kvconf_error());
        return 2;
    }
    printf("[INFO] 配置: %s\n",
           conf_path ? conf_path : "(未找到，用内置默认值)");

    /* ── ② 命令行参数：给了就覆盖配置 ── */
    for (int i = 1; i < argc; i++) {
        if      (!strcmp(argv[i], "--n")        && i + 1 < argc) n        = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--start")    && i + 1 < argc) start    = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--port")     && i + 1 < argc) port     = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--ip")       && i + 1 < argc) ip       = argv[++i];
        else if (!strcmp(argv[i], "--sentinel") && i + 1 < argc) sentinel = argv[++i];
        else if (!strcmp(argv[i], "--save"))                     save     = 1;
        else { fprintf(stderr, "未知参数: %s\n", argv[i]); return 2; }
    }

    /* ── ③ 没在命令行指定 → 用配置里的主节点 ── */
    if (ip == NULL) {
        /* listen_ip 是 0.0.0.0 说明所有网卡都能连，那就用 address 去连；
           绑定了具体 IP 就直接用它 */
        if (strcmp(conf.master.listen_ip, "0.0.0.0") != 0)
            ip = conf.master.listen_ip;
        else
            ip = conf.master.address;
    }
    if (port == 0)
        port = conf.master.listen_port;

    printf("[INFO] 目标主节点 %s:%d\n", ip, port);

    /* ── ④ 连接 ── */
    kv_init_articles();

    int fd = kv_connect(ip, port);
    if (fd < 0) { perror("connect"); return 1; }

    char   key[KV_KEY_MAX], val[KV_VAL_MAX];
    size_t klen, vlen;

    double t0    = kv_timestamp();
    int    total = 0;

    /* ── ⑤ 窗口式填充 ── */
    for (int i = start; i < start + n; ) {
        size_t off = 0;
        int    cnt = 0;

        /* 拼一批：条数 ≤ KV_WINDOW_N 且 字节数 < KV_WINDOW_BYTES */
        while (i < start + n && cnt < KV_WINDOW_N && off < KV_WINDOW_BYTES) {
            kv_build_case(i, key, &klen, val, &vlen);

            int flen = kv_build_set(g_batch + off, sizeof(g_batch) - off,
                                    key, klen, val, vlen);
            if (flen < 0) {
                fprintf(stderr, "组帧失败 i=%d（klen=%zu vlen=%zu）\n",
                        i, klen, vlen);
                close(fd);
                return 1;
            }
            off += (size_t)flen;
            i++; cnt++;
        }

        /* 整批一次发出去 */
        if (kv_send_all(fd, g_batch, off) != 0) {
            fprintf(stderr, "发送失败（i 约 %d）\n", i);
            close(fd);
            return 1;
        }

        /* 读回这一批的应答 */
        for (int j = 0; j < cnt; j++) {
            reply_kind_t k;
            char         r[128];
            size_t       rl;

            if (kv_read_reply(fd, &k, r, sizeof(r), &rl) != 0) {
                fprintf(stderr, "读应答失败（i=%d）\n", i - cnt + j);
                close(fd);
                return 1;
            }
            if (k != REPLY_STATUS) {
                fprintf(stderr, "SET 失败 i=%d：%.*s\n",
                        i - cnt + j, (int)rl, r);
                close(fd);
                return 1;
            }
        }
        total += cnt;
    }

    double dt = kv_timestamp() - t0;
    printf("[PASS] fill start=%d n=%d elapsed=%.2fs (%.0f cmd/s)\n",
           start, total, dt, dt > 0 ? (double)total / dt : 0.0);

    /* ── ⑥ 哨兵：最后插（字典序最大，全量同步时最后才被推） ── */
    if (put_sentinel(fd, sentinel) != 0) {
        fprintf(stderr, "哨兵写入失败: %s\n", sentinel);
        close(fd);
        return 1;
    }
    printf("[INFO] 哨兵已写入: %s=done\n", sentinel);

    /* ── ⑦ 可选 SAVE ── */
    if (save) {
        int rc = do_save(fd);
        close(fd);
        return rc ? 1 : 0;
    }

    close(fd);
    return 0;
}