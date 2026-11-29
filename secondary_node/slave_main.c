/* 从节点入口。
   和主节点的区别：不读本地文件、不挂 AOF 钩子、不注册 SYNC 钩子，
   只启动"同步协程 + 网络层"。 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/stat.h>    /* mkdir */
#include "kv_conf.h"
#include "kvbuf.h"
#include "kv_foreach.h"
#include "kv_persist.h"  /* DATA_DIR */
#include "kv_repl.h"

/* protocol() 定义在 flash_kvstore.c，这里只需要声明 */
extern int protocol(int argc, char **argv, size_t *argvlen,
                    char *response, int conn_fd);

#define REACTOR 1
#define PROACTOR 2
#define NTYCO 3

#define ARRAY_S 1
#define RBTREE_S 2
#define HASH_S 3
#define SKIPLIST_S 4

#ifndef NET_ENGINE
#define NET_ENGINE NTYCO
#endif

#ifndef STORE_ENGINE
#define STORE_ENGINE SKIPLIST_S
#endif

#if NET_ENGINE == REACTOR
#include "reactor.h"
#elif NET_ENGINE == PROACTOR
#include "proactor.h"
#elif NET_ENGINE == NTYCO
#include "coroutinue.h"
#endif

#if STORE_ENGINE == ARRAY_S
#include "array.h"
#elif STORE_ENGINE == RBTREE_S
#include "RBTREE.h"
#elif STORE_ENGINE == HASH_S
#include "hashmap.h"
#elif STORE_ENGINE == SKIPLIST_S
#include "skiplist.h"
#endif

#ifndef KV_FREE
#include "kvmemctl.h"
#endif

int main(void)
{
    kvconf_t conf;

    /*  日志先起：级别用默认值，保证"配置读失败"能被报出来 */
    kvlog_init(LOG_INFO);

  
    kvconf_default(&conf);
    if (kvconf_load(KV_CONF_PATH, &conf) != 0) {
        log_error("配置加载失败: %s", kvconf_error());
        return -1;
    }


    kvlog_set_level(conf.log_level);

    log_info("从节点 监听 %s:%d  本机标识=%s  连接主节点 %s:%d",
             conf.slave.listen_ip, conf.slave.listen_port, conf.slave.address,
             conf.master.address, conf.master.listen_port);
    kv_mempool_init();

    kv_store_engine_create();        

    /* 启动同步协程。必须在 coroutinue_start 之前：它只是入队 */
    if (kv_repl_slave_start(conf.master.address, conf.master.listen_port, protocol) != 0) {
        log_error("启动从节点同步失败（当前网络层不支持从节点）");
        return -1;
    }

    /* 网络层启动（死循环）。从节点同时对外提供读服务 */
#if (NET_ENGINE == REACTOR)
    reactor_start(conf.slave.listen_port, protocol);
#elif (NET_ENGINE == PROACTOR)
    proactor_start(conf.slave.listen_port, protocol);
#elif NET_ENGINE == NTYCO
    coroutinue_start(conf.slave.listen_port, protocol);
#endif

#if (STORE_ENGINE == ARRAY_S)
    kv_array_distory(kv_array);
#elif (STORE_ENGINE == RBTREE_S)
    RBTREE_destroy(T);
#elif (STORE_ENGINE == HASH_S)
    hashmap_destroy(hash);
#elif (STORE_ENGINE == SKIPLIST_S)
    skiplist_destroy(sl);
#endif
    kv_mempool_destroy();
    return 0;
}