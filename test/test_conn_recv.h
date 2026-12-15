#ifndef TEST_CONN_RECV_H
#define TEST_CONN_RECV_H

#include <stddef.h>

/* 一条应答的类型 */
typedef enum {
    REPLY_STATUS,   /* +...   */
    REPLY_ERROR,    /* -...   */
    REPLY_BULK,     /* $len...*/
    REPLY_NIL,      /* $-1    */
    REPLY_INT       /* :...    */
} reply_kind_t;

/* 建立 TCP 连接；失败返回 -1 */
int test_connect(const char *ip, int port);

/* 把 len 字节全部发送出去；成功返回 0 */
int test_send_all(int fd, const void *buf, size_t len);

/* 读一条完整应答：成功返回 0，通信或格式错误返回 -1。
   data 用于接收应答正文，并自动补 '\0'。 */
int test_read_reply(int fd, reply_kind_t *kind,
                    char *data, size_t datasz, size_t *datalen);

#endif /* TEST_CONN_RECV_H */