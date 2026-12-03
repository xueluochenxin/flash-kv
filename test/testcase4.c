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

    const char *ip   = kv_node_ip(&conf.slave);
    int         port = conf.slave.listen_port;

    printf("[INFO] 从节点 %s:%d，准备校验 %d 条\n", ip, port, KV_N_TOTAL);

    kv_init_articles();

    int fd = kv_connect(ip, port);
    if (fd < 0) { perror("connect slave"); return 1; }

    /* ① 等全量 10w 到齐 */
    printf("[INFO] 等待全量同步（%s）...\n", KV_SENTINEL1);
    if (kv_wait_sentinel(fd, KV_SENTINEL1, 100, 100) != 0) {
        printf("[FAIL] 全量同步超时（10 秒）\n");
        close(fd);
        return 1;
    }
    printf("[INFO] 全量已到齐\n");

    /* ② 等增量 5w 追上 */
    printf("[INFO] 等待增量同步（%s）...\n", KV_SENTINEL2);
    if (kv_wait_sentinel(fd, KV_SENTINEL2, 100, 100) != 0) {
        printf("[FAIL] 增量同步超时（10 秒）\n");
        close(fd);
        return 1;
    }
    printf("[INFO] 增量已追上，开始校验\n");

    /* ③ 全量校验 15w */
    double t0   = kv_timestamp();
    int    fail = kv_verify_all(fd, KV_N_TOTAL);
    double dt   = kv_timestamp() - t0;

    close(fd);

    if (fail < 0) { printf("[FAIL] 通信错误\n"); return 1; }

    printf("[%s] verify-slave n=%d fail=%d elapsed=%.2fs\n",
           fail == 0 ? "PASS" : "FAIL", KV_N_TOTAL, fail, dt);

    return fail == 0 ? 0 : 1;
}