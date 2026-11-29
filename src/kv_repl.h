#ifndef KV_REPL_H
#define KV_REPL_H

#include <stddef.h>
#include "kvbuf.h"          /* kv_handler_fn */

/* 目前是空实现，保留是为了 main 里那句话不用改 */
int kv_repl_master_init(void);

/* SYNC 命令的执行体：登记从节点 + 推全量。返回 0 成功。
   由 flash_kvstore.c 的 protocol() 调用（不再走 kvbuf 的钩子）。 */
int kv_repl_sync_hook(int conn_fd);

/* 广播一条写命令给所有从节点（由 AOF 钩子调用） */
void kv_repl_broadcast(const char *raw, size_t len);

/* 连接关闭时调用：把 fd 从从节点表里移除 */
void kv_repl_on_close(int fd);

/* 启动同步协程：连主节点 → 拉全量 → 持续重放。
   必须在本进程的调度器（coroutinue_start）启动之前调用。 */
int kv_repl_slave_start(const char *master_ip, int master_port,
                        kv_handler_fn handler);

/* 本进程是不是从节点 */
int kv_repl_is_slave(void);

int kv_repl_is_slave_fd(int fd);

#endif /* KV_REPL_H */