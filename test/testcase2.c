#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "common.h"

int main(void)
{
    kvconf_t    conf;
    const char *path = NULL;

    if (kv_load_conf(&conf, &path) != 0) {
        fprintf(stderr, "配置解析失败: %s\n", kvconf_error());
        return 2;
    }

    const char *ip   = kv_node_ip(&conf.master);
    int         port = conf.master.listen_port;

    printf("[INFO] 主节点 %s:%d，校验 %d 条\n", ip, port, KV_N_FILL);

    kv_init_articles();

    int fd = kv_connect(ip, port);
    if (fd < 0) { perror("connect master"); return 1; }

    double t0   = kv_timestamp();
    int    fail = kv_verify_all(fd, KV_N_FILL);
    double dt   = kv_timestamp() - t0;

    close(fd);

    if (fail < 0) { printf("[FAIL] 通信错误\n"); return 1; }

    printf("[%s] verify-master n=%d fail=%d elapsed=%.2fs\n",
           fail == 0 ? "PASS" : "FAIL", KV_N_FILL, fail, dt);

    return fail == 0 ? 0 : 1;
}