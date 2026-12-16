#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <unistd.h>
#include "test_action.h"

/* testcase1
   前置：主节点是空库。
   动作：批量插入 TEST_N_FILL 条，写哨兵1，发送 SAVE。
   统计：只统计批量插入，不含哨兵和 SAVE。 */
int main(void)
{
    kvconf_t    conf;
    const char *path = NULL;

    if (test_load_conf(&conf, &path) != 0) {
        fprintf(stderr, "配置解析失败: %s\n", kvconf_error());
        return 2;
    }
    printf("[INFO] 配置: %s\n", path ? path : "(未找到，用默认值)");

    const char *ip   = test_node_ip(&conf.master);
    int         port = conf.master.listen_port;

    printf("[INFO] 主节点 %s:%d，插入 %d 条\n", ip, port, TEST_N_FILL);

    //test_data_init();

    int fd = test_connect(ip, port);
    if (fd < 0) {
        perror("connect master");
        return 1;
    }

    double t0 = test_now();

    if (test_set_range_batched(fd, 0, TEST_N_FILL) != 0) {
        printf("[FAIL] 插入失败\n");
        close(fd);
        return 1;
    }

    double dt = test_now() - t0;
    test_report_stat("fill", (size_t)TEST_N_FILL, 0, dt);

    if (test_put_sentinel(fd, TEST_SENTINEL1) != 0) {
        printf("[FAIL] 哨兵写入失败\n");
        close(fd);
        return 1;
    }

    int rc = test_save(fd);
    close(fd);
    return rc ? 1 : 0;
}