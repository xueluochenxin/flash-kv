#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <unistd.h>
#include "test_action.h"

/* testcase4
   前置：testcase1、2、3 已完成，从节点已启动并完成同步。 */
int main(void)
{
    kvconf_t    conf;
    const char *path = NULL;

    if (test_load_conf(&conf, &path) != 0) {
        fprintf(stderr, "配置解析失败: %s\n", kvconf_error());
        return 2;
    }

    const char *ip   = test_node_ip(&conf.slave);
    int         port = conf.slave.listen_port;

    printf("[INFO] 从节点 %s:%d，准备校验 %d 条\n", ip, port, TEST_N_TOTAL);

    //test_data_init();

    int fd = test_connect(ip, port);
    if (fd < 0) {
        perror("connect slave");
        return 1;
    }

    printf("[INFO] 等待全量同步（%s）...\n", TEST_SENTINEL1);
    if (test_wait_sentinel(fd, TEST_SENTINEL1, 100, 100) != 0) {
        printf("[FAIL] 全量同步超时（10 秒）\n");
        close(fd);
        return 1;
    }
    printf("[INFO] 全量已到齐\n");

    printf("[INFO] 等待增量同步（%s）...\n", TEST_SENTINEL2);
    if (test_wait_sentinel(fd, TEST_SENTINEL2, 100, 100) != 0) {
        printf("[FAIL] 增量同步超时（10 秒）\n");
        close(fd);
        return 1;
    }
    printf("[INFO] 增量已追上，开始校验\n");

    double t0   = test_now();
    int    fail = test_verify_present_batched(fd, 0, TEST_N_TOTAL);
    double dt   = test_now() - t0;

    close(fd);

    if (fail < 0) {
        printf("[FAIL] 通信错误\n");
        return 1;
    }

    test_report_stat("verify-slave", (size_t)TEST_N_TOTAL, fail, dt);
    return fail == 0 ? 0 : 1;
}