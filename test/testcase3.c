#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <unistd.h>
#include "test_action.h"

/* testcase3
   前置：testcase1、testcase2 已成功完成。 */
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

    printf("[INFO] 主节点 %s:%d，再插入 %d 条（i=%d..%d）\n",
           ip, port, TEST_N_MORE, TEST_N_FILL, TEST_N_FILL + TEST_N_MORE - 1);

    //test_data_init();

    int fd = test_connect(ip, port);
    if (fd < 0) {
        perror("connect master");
        return 1;
    }

    double t0 = test_now();

    if (test_set_range_batched(fd, TEST_N_FILL, TEST_N_MORE) != 0) {
        printf("[FAIL] 插入失败\n");
        close(fd);
        return 1;
    }

    double dt = test_now() - t0;
    test_report_stat("fill-more", (size_t)TEST_N_MORE, 0, dt);

    if (test_put_sentinel(fd, TEST_SENTINEL2) != 0) {
        printf("[FAIL] 哨兵2写入失败\n");
        close(fd);
        return 1;
    }

    close(fd);
    return 0;
}