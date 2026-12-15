#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <unistd.h>
#include "test_action.h"

/* testcase5
   运行顺序：testcase1 -> testcase2 -> testcase5
   前置：testcase1 已写入 0..TEST_N_FILL-1，testcase2 已校验它们存在。
   动作：批量删除这 100000 条，再批量确认它们都不存在，并确认哨兵1仍在。
   注意：testcase5 执行后，testcase2 再运行会失败，这是预期结果。
   本用例不发送 SAVE。 */
int main(void)
{
    kvconf_t    conf;
    const char *path = NULL;

    if (test_load_conf(&conf, &path) != 0) {
        fprintf(stderr, "配置解析失败: %s\n", kvconf_error());
        return 2;
    }

    const char *ip   = test_node_ip(&conf.master);
    int         port = conf.master.listen_port;

    printf("[INFO] 主节点 %s:%d，删除 %d 条\n", ip, port, TEST_N_FILL);

    int fd = test_connect(ip, port);
    if (fd < 0) {
        perror("connect master");
        return 1;
    }

    double t0 = test_now();

    if (test_del_range_batched(fd, 0, TEST_N_FILL) != 0) {
        printf("[FAIL] 批量删除失败\n");
        close(fd);
        return 1;
    }

    double dt = test_now() - t0;
    test_report_stat("delete", (size_t)TEST_N_FILL, 0, dt);

    t0 = test_now();
    int fail = test_verify_absent_batched(fd, 0, TEST_N_FILL);
    dt = test_now() - t0;

    if (fail < 0) {
        printf("[FAIL] 删除结果校验通信错误\n");
        close(fd);
        return 1;
    }

    test_report_stat("verify-absent", (size_t)TEST_N_FILL, fail, dt);

    if (test_exists(fd, TEST_SENTINEL1) != 1) {
        printf("[FAIL] 删除范围外的哨兵 %s 丢失\n", TEST_SENTINEL1);
        close(fd);
        return 1;
    }
    printf("[PASS] 哨兵 %s 仍在\n", TEST_SENTINEL1);

    close(fd);
    return fail == 0 ? 0 : 1;
}