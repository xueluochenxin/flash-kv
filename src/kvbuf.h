#ifndef KVBUF_H
#define KVBUF_H

#include <stddef.h>
#define KV_BUF_MIN_CAP 256
#define KV_MAX_ARG 16
#define KV_MAX_ARG_LEN  (4u * 1024u * 1024u) 
#define KV_MAX_FRAME_LEN   (8u * 1024u * 1024u) 



typedef struct kvbuf {
    char   *p;
    size_t  len;
    size_t  cap;
} kvbuf;

void kvbuf_init(kvbuf *b);
void kvbuf_destroy(kvbuf *b);
void kvbuf_reset(kvbuf *b);
int  kvbuf_reserve(kvbuf *b, size_t need);
int  kvbuf_append(kvbuf *b, const char *data, size_t n);
typedef int (*kv_handler_fn)(int argc, char **argv, size_t *argvlen,
                             char *response, int conn_fd);//返回值表示写入了多少字节
int kvbuf_process(kvbuf *rbuf, kvbuf *sbuf,
                  kv_handler_fn handler,int conn_fd);
void   kv_note_cmd_len(size_t len);//比较一下长度，如果不够就更新
size_t kv_max_cmd_len(void);//得到最大长度
typedef void (*kv_aof_fn)(const char *raw, size_t len);//拿到写的原始字节
void kv_set_aof_hook(kv_aof_fn fn);
/* 应用后钩子：handler 执行完之后才调，用来把写命令广播给从节点。
   为什么不塞进 AOF 钩子：广播会 yield（nty_send 缓冲满时），
   一旦 yield 发生在 handler 之前，本地执行顺序和广播顺序就会错开，
   导致主从不一致。 */

typedef kv_aof_fn kv_applied_fn;
void kv_set_applied_hook(kv_applied_fn fn);
#endif