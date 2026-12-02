//然后testcase3.c是给先从节点发送5w个get,判断数据是否一致。 
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common.h"
#include "kv_conf.h"

/* 和 testcase1/2 里那份一样 */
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
    return 0;
}

int main(int argc, char **argv)
{
    kvconf_t    conf;
    const char *conf_path = NULL;
    const char *ip        = NULL;              /* NULL = 用配置里的 */
    int         port      = 0;                 /* 0    = 用配置里的 */
    int         n         = 150000;            /* 10w（全量）+ 5w（增量） */

    /* ── ① 读配置 ── */
    if (load_config(&conf, &conf_path) != 0) {
        fprintf(stderr, "配置解析失败: %s\n", kvconf_error());
        return 2;
    }
    printf("[INFO] 配置: %s\n",
           conf_path ? conf_path : "(未找到，用内置默认值)");

    /* ── ② 命令行覆盖 ── */
    for (int i = 1; i < argc; i++) {
        if      (!strcmp(argv[i], "--n")    && i + 1 < argc) n    = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--port") && i + 1 < argc) port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--ip")   && i + 1 < argc) ip   = argv[++i];
        else { fprintf(stderr, "未知参数: %s\n", argv[i]); return 2; }
    }

    /* ── ③ 解析目标：从节点（注意是 slave 段） ── */
    if (ip == NULL) {
        if (strcmp(conf.slave.listen_ip, "0.0.0.0") != 0)
            ip = conf.slave.listen_ip;
        else
            ip = conf.slave.address;
    }
    if (port == 0)
        port = conf.slave.listen_port;

    printf("[INFO] 目标从节点 %s:%d\n", ip, port);

    /* ── ④ 连接（本机双进程测试时，配置里的 slave.address 可能连不上） ── */
    kv_init_articles();

    int fd = kv_connect(ip, port);
    if (fd < 0) { perror("connect slave"); return 1; }

    /* ── ⑤ 等第一个哨兵：全量 10w 到齐 ── */
    printf("[INFO] 等待全量同步完成（zzz_sentinel）...\n");
    if (kv_wait_sentinel(fd, "zzz_sentinel", 100, 100) != 0) {
        printf("[FAIL] 全量同步超时（10 秒内没等到 zzz_sentinel）\n");
        close(fd);
        return 1;
    }
    printf("[INFO] 全量已到齐\n");

    /* ── ⑥ 等第二个哨兵：增量 5w 也追上了 ── */
    printf("[INFO] 等待增量同步追上（zzz_sentinel2）...\n");
    if (kv_wait_sentinel(fd, "zzz_sentinel2", 100, 100) != 0) {
        printf("[FAIL] 增量同步超时（10 秒内没等到 zzz_sentinel2）\n");
        close(fd);
        return 1;
    }
    printf("[INFO] 增量已追上，开始校验 %d 条\n", n);

    /* ── ⑦ 全量校验 ── */
    double t0   = kv_timestamp();
    int    fail = kv_verify_all(fd, n);
    double dt   = kv_timestamp() - t0;

    close(fd);

    if (fail < 0) {
        printf("[FAIL] verify 通信错误（连接断开或超时）\n");
        return 1;
    }

    printf("[%s] verify-slave n=%d fail=%d elapsed=%.2fs\n",
           fail == 0 ? "PASS" : "FAIL", n, fail, dt);

    if (fail != 0)
        printf("[HINT] 看失败 key 的前缀定位哪条链路坏了：\n"
               "       k0xxxx / article_* / 特殊用例 → 全量同步（repl_full_sync）\n"
               "       k1xxxxx                        → 增量广播（kv_repl_broadcast）\n");

    return fail == 0 ? 0 : 1;
}