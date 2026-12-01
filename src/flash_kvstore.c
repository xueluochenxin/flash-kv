#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <unistd.h>   /* fsync()  */
#include <sys/stat.h> /* mkdir()  */
#include "kvlog.h"
#include "kvbuf.h"      /* kv_load 里要用 kvbuf_process */
#include "kv_foreach.h" /* dump 里要用 kv_store_foreach */
#include "kv_persist.h" /* kv_dump / kv_load / kv_aof_open */
#include "kv_repl.h"    /* kv_repl_master_init / kv_repl_slave_start / kv_repl_is_slave */
#include "kv_conf.h"
// static FILE *g_aof_fp = NULL;
/////////////////////////////////////////////** */////////////////////////////////////////////

#define REACTOR 1
#define PROACTOR 2
#define NTYCO 3

#define ARRAY_S 1
#define RBTREE_S 2
#define HASH_S 3
#define SKIPLIST_S 4

/* 由 Makefile 用 -DNET_ENGINE=... / -DSTORE_ENGINE=... 指定；
   如果直接 gcc 编译没带 -D，就回退到这里的默认值 */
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
////

static int g_persist_mode = PERSIST_SNAPSHOT;

int protocol(int argc, char **argv, size_t *argvlen, char *response, int conn_fd)
{
    if (argc < 1 || argvlen[0] == 0)
        return kv_reply(response, "-INVALID\r\n", 10);

    /* ── SAVE：只有全量持久化模式允许 ── */
    if (strcmp(argv[0], "SAVE") == 0) {
        if (argc != 1)
            return kv_reply(response, "-INVALID\r\n", 10);

        if (g_persist_mode != PERSIST_SNAPSHOT)
            return kv_reply(response, "-INVALID\r\n", 10);

        if (kv_dump(SNAPSHOT) != 0)
            return kv_reply(response, "-WRONG\r\n", 8);

        //kv_aof_truncate();
        return kv_reply(response, "+OK\r\n", 5);
    }

    /* ── SYNC：登记从节点 + 推全量（走 kv_net_push，不占 response） ── */
    if (strcmp(argv[0], "SYNC") == 0) {
        if (argc != 1)
            return kv_reply(response, "-INVALID\r\n", 10);

        if (kv_repl_sync_hook(conn_fd) != 0)
            return kv_reply(response, "-WRONG\r\n", 8);

        return 0;              /* 没有应答字节，全量已经 push 出去了 */
    }

    /* ── 其余交给存储引擎 ── */
#if (STORE_ENGINE == ARRAY_S)
    return kvs_array_exec(argc, argv, argvlen, response, conn_fd);
#elif (STORE_ENGINE == RBTREE_S)
    return kvs_rbtree_exec(argc, argv, argvlen, response, conn_fd);
#elif (STORE_ENGINE == HASH_S)
    return kvs_hashmap_exec(argc, argv, argvlen, response, conn_fd);
#elif (STORE_ENGINE == SKIPLIST_S)
    return kvs_skiplist_exec(argc, argv, argvlen, response, conn_fd);
#endif
}

int kv_store_foreach(kv_visit_fn fn, void *arg)
{
#if STORE_ENGINE == ARRAY_S
    return kvs_array_foreach(fn, arg);
#elif STORE_ENGINE == RBTREE_S
    return kvs_rbtree_foreach(fn, arg);
#elif STORE_ENGINE == HASH_S
    return kvs_hash_foreach(fn, arg);
#elif STORE_ENGINE == SKIPLIST_S
    return kvs_skiplist_foreach(fn, arg);
#endif
}
void kv_store_clear(void)
{
#if STORE_ENGINE == ARRAY_S
    kv_array_distory(kv_array);
    kv_array_create(&kv_array);
#elif STORE_ENGINE == RBTREE_S
    rbtree_clear(T);
#elif STORE_ENGINE == HASH_S
    hashmap_clear(hash);
#elif STORE_ENGINE == SKIPLIST_S
    skiplist_clear(sl);
#endif
}
void kv_store_engine_create(void)
{
#if STORE_ENGINE == ARRAY_S
    kv_array_create(&kv_array);
#elif STORE_ENGINE == RBTREE_S
    T = RBTREE_create();
#elif (STORE_ENGINE == HASH_S)
    hash = hashmap_create(0);
#elif (STORE_ENGINE == SKIPLIST_S)
    sl = skiplist_create(0);
#endif
}

#ifndef KV_SLAVE_BUILD        /* 从节点构建时，这个 main 不参与编译 */
int main(void)
{
    kvconf_t conf;

    kvlog_init(LOG_INFO);
    kvconf_default(&conf);
    if (kvconf_load(KV_CONF_PATH, &conf) != 0) {
        log_error("配置加载失败: %s", kvconf_error());
        return -1;
    }

    kvlog_set_level(conf.log_level);
    g_persist_mode = conf.persist_mode;

    log_info("主节点 监听 %s:%d  本机标识=%s  持久化=%s",
             conf.master.listen_ip, conf.master.listen_port, conf.master.address,
             conf.persist_mode == PERSIST_SNAPSHOT ? "snapshot" : "incremental");
    kv_mempool_init();
    if (mkdir(DATA_DIR, 0755) != 0 && errno != EEXIST)
    {
        perror("mkdir " DATA_DIR);
        return -1;
    }

    kv_store_engine_create();

    int incremental = (conf.persist_mode == PERSIST_INCREMENTAL);


    /* ── 按模式决定读哪份文件 ── */
    if (incremental) {
        if (kv_load_mmap(SNAPSHOT, protocol) != 0) {
            log_error("加载 AOF 失败: %s", AOF_FILE);
            return -1;
        }
        log_info("已加载 AOF %s", AOF_FILE);
    } else {
        if (kv_load_mmap(SNAPSHOT, protocol) != 0) {
            log_error("加载快照失败: %s", SNAPSHOT);
            return -1;
        }
        log_info("已加载快照 %s", SNAPSHOT);
    }

    /* ── 钩子必须注册（广播）；文件只在增量模式打开 ── */
    if (kv_write_hook_init(AOF_FILE, incremental) != 0) {
        log_error("打开 AOF 失败: %s", AOF_FILE);
        return -1;
    }

    kv_repl_master_init();          /* 注册 SYNC 钩子 */
#if (NET_ENGINE == REACTOR)

    reactor_start(conf.master.listen_port, protocol);
#elif (NET_ENGINE == PROACTOR)
    proactor_start(conf.master.listen_port, protocol);
#elif NET_ENGINE == NTYCO
    coroutinue_start(conf.master.listen_port, protocol);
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
#endif