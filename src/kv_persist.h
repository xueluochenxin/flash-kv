#ifndef KV_PERSIST_H
#define KV_PERSIST_H

#include <stddef.h>
#include "kvbuf.h"

#define DATA_DIR  "./data"
#define SNAPSHOT  DATA_DIR "/snapshot.aof"
#define AOF_FILE  DATA_DIR "/appendonly.aof"

/* 全量：遍历内存 → 写快照（tmp + fsync + rename 原子替换） */
int kv_dump(const char *path);

/* 把命令流文件回放进内存。快照和 AOF 共用这一个函数 */
int kv_load(const char *path, kv_handler_fn handler);

int kv_write_hook_init(const char *aof_path, int enable_file);


//mmap
int kv_load_mmap(const char *path, kv_handler_fn handler);
//io_uring 落盘
int  kv_uring_open(const char *path);
int  kv_uring_append(const char *buf, size_t len);
void kv_uring_close(void);

#endif /* KV_PERSIST_H */