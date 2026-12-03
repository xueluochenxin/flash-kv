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
    printf("[INFO] 配置: %s\n", path ? path : "(未找到，用默认值)");

    const char *ip   = kv_node_ip(&conf.master);
    int         port = conf.master.listen_port;

    printf("[INFO] 主节点 %s:%d，插入 %d 条\n", ip, port, KV_N_FILL);

    kv_init_articles();

    int fd = kv_connect(ip, port);
    if (fd < 0) { perror("connect master"); return 1; }

    double t0 = kv_timestamp();

    if (kv_fill_range(fd, 0, KV_N_FILL) != 0) {
        printf("[FAIL] 插入失败\n");
        close(fd);
        return 1;
    }
    if (kv_put_sentinel(fd, KV_SENTINEL1) != 0) {
        printf("[FAIL] 哨兵写入失败\n");
        close(fd);
        return 1;
    }

    double dt = kv_timestamp() - t0;
    printf("[PASS] fill n=%d elapsed=%.2fs (%.0f cmd/s)\n",
           KV_N_FILL, dt, dt > 0 ? KV_N_FILL / dt : 0.0);

    /* ★ 关键：永远发 SAVE —— snapshot 模式靠它落盘 */
    int rc = kv_save(fd);
    close(fd);
    return rc ? 1 : 0;
}