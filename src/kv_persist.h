#ifndef KV_PERSIST_H
#define KV_PERSIST_H

#include <stddef.h>
#include "kvbuf.h"

#define DATA_DIR  "./data"
#define SNAPSHOT  DATA_DIR "/snapshot.aof"
#define AOF_FILE  DATA_DIR "/appendonly.aof"

/* 全量：遍历内存 → 写快照（tmp + fsync + rename 原子替换） */
int kv_dump(const char *path);

/* 从文件回放。kv_load 走 read()，kv_load_mmap 走 mmap（失败回退 kv_load） */
int kv_load(const char *path, kv_handler_fn handler);
int kv_load_mmap(const char *path, kv_handler_fn handler);

/* 注册写钩子。钩子永远注册（主从广播靠它）；enable_file=1 才真的落 AOF。
   同时会初始化 io_uring 的 ring —— AOF 和快照共用它 */
int kv_write_hook_init(const char *aof_path, int enable_file);

/* io_uring 落盘：一个 ring 服务所有目标 fd（AOF / 快照 tmp） */
int  kv_uring_init(void);
int  kv_uring_write(int fd, const char *buf, size_t len);
int  kv_uring_fsync(int fd);
void kv_uring_close(void);

#endif /* KV_PERSIST_H */