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

    printf("[INFO] 主节点 %s:%d，再插入 %d 条（i=%d..%d）\n",
           ip, port, KV_N_MORE, KV_N_FILL, KV_N_FILL + KV_N_MORE - 1);

    kv_init_articles();

    int fd = kv_connect(ip, port);
    if (fd < 0) { perror("connect master"); return 1; }

    double t0 = kv_timestamp();

    if (kv_fill_range(fd, KV_N_FILL, KV_N_MORE) != 0) {
        printf("[FAIL] 插入失败\n");
        close(fd);
        return 1;
    }
    if (kv_put_sentinel(fd, KV_SENTINEL2) != 0) {
        printf("[FAIL] 哨兵2写入失败\n");
        close(fd);
        return 1;
    }

    double dt = kv_timestamp() - t0;
    printf("[PASS] fill-more n=%d elapsed=%.2fs\n", KV_N_MORE, dt);

    close(fd);
    return 0;
}