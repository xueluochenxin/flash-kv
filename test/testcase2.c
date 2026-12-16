#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <unistd.h>
#include "test_action.h"

/* testcase2
   前置：testcase1 已成功完成，0..TEST_N_FILL-1 已写入主节点。 */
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

    printf("[INFO] 主节点 %s:%d，校验 %d 条\n", ip, port, TEST_N_FILL);

    //test_data_init();

    int fd = test_connect(ip, port);
    if (fd < 0) {
        perror("connect master");
        return 1;
    }

    double t0   = test_now();
    int    fail = test_verify_present_batched(fd, 0, TEST_N_FILL);
    double dt   = test_now() - t0;

    close(fd);

    if (fail < 0) {
        printf("[FAIL] 通信错误\n");
        return 1;
    }

    test_report_stat("verify-master", (size_t)TEST_N_FILL, fail, dt);
    return fail == 0 ? 0 : 1;
}