//testcase2.c:给主节点发送10w个get命令，判断主节点load后数据是否一致。
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common.h"
#include "kv_conf.h"

/* 和 testcase1 里那份一样：按 ./ → ../ → ../../ 找 config.json
   （三个 testcase 都用到，等 testcase3 给完后会统一抽到 common.c） */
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
    return 0;                       /* 没找到：用默认值 */
}

int main(int argc, char **argv)
{
    kvconf_t    conf;
    const char *conf_path = NULL;
    const char *ip        = NULL;              /* NULL = 用配置里的 */
    int         port      = 0;                 /* 0    = 用配置里的 */
    int         n         = 100000;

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

    /* ── ③ 解析目标：主节点 ── */
    if (ip == NULL) {
        if (strcmp(conf.master.listen_ip, "0.0.0.0") != 0)
            ip = conf.master.listen_ip;
        else
            ip = conf.master.address;
    }
    if (port == 0)
        port = conf.master.listen_port;

    printf("[INFO] 目标主节点 %s:%d\n", ip, port);
    printf("[INFO] 校验范围 i=0..%d\n", n - 1);

    /* ── ④ 连接 ── */
    kv_init_articles();

    int fd = kv_connect(ip, port);
    if (fd < 0) { perror("connect"); return 1; }

    /* ── ⑤ 全量校验 ── */
    double t0   = kv_timestamp();
    int    fail = kv_verify_all(fd, n);
    double dt   = kv_timestamp() - t0;

    close(fd);

    if (fail < 0) {
        printf("[FAIL] verify 通信错误（连接断开或超时）\n");
        return 1;
    }

    printf("[%s] verify n=%d fail=%d elapsed=%.2fs\n",
           fail == 0 ? "PASS" : "FAIL", n, fail, dt);



    return fail == 0 ? 0 : 1;
}