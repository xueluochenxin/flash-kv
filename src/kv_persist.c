#include "kv_persist.h"
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <liburing.h>

#include "kvbuf.h"
#include "kv_foreach.h"
#include "kvlog.h"

/* ══════════════ io_uring 落盘 ══════════════
 *
同步语义，每次提交完了等着返回结果再处理，异步太复杂了先不管.
 */

static struct io_uring g_ring;
static int g_ring_on = 0;

int kv_uring_init(void)
{
    if (io_uring_queue_init(64, &g_ring, 0) != 0)
        return -1;

    g_ring_on = 1;
    return 0;
}

int kv_uring_write(int fd, const char *buf, size_t len)
{
    if (!g_ring_on)
        return -1;

    size_t off = 0;

    while (off < len) {
        struct io_uring_sqe *sqe = io_uring_get_sqe(&g_ring);
        if (sqe == NULL)
            return -1;

        /* offset 传 -1：用文件当前偏移；配合 O_APPEND 就是追加写 */
        io_uring_prep_write(sqe, fd, buf + off,
                            (unsigned)(len - off), (unsigned long long)-1);

        if (io_uring_submit(&g_ring) < 0)
            return -1;

        struct io_uring_cqe *cqe = NULL;
        if (io_uring_wait_cqe(&g_ring, &cqe) < 0)
            return -1;

        int res = cqe->res;
        io_uring_cqe_seen(&g_ring, cqe);

        if (res < 0) {
            log_error("io_uring write: %s", strerror(-res));  /* 错误码在 res 里 */
            return -1;
        }
        if (res == 0) {
            log_error("io_uring write 返回 0（没写进去）");
            return -1;
        }

        off += (size_t)res;
    }
    return 0;
}

int kv_uring_fsync(int fd)
{
    if (!g_ring_on)
        return -1;

    struct io_uring_sqe *sqe = io_uring_get_sqe(&g_ring);
    if (sqe == NULL)
        return -1;

    io_uring_prep_fsync(sqe, fd, 0);        /* 0 = 完整 fsync */

    if (io_uring_submit(&g_ring) < 0)
        return -1;

    struct io_uring_cqe *cqe = NULL;
    if (io_uring_wait_cqe(&g_ring, &cqe) < 0)
        return -1;

    int res = cqe->res;
    io_uring_cqe_seen(&g_ring, cqe);

    if (res < 0) {
        log_error("io_uring fsync: %s", strerror(-res));
        return -1;
    }
    return 0;
}

void kv_uring_close(void)
{
    if (!g_ring_on)
        return;

    io_uring_queue_exit(&g_ring);
    g_ring_on = 0;
}

/* ══════════════ AOF 追加写 ══════════════ */

static int g_aof_fd      = -1;      /* AOF 的 fd；快照模式恒为 -1 */
static int g_aof_file_on = 0;       /* 只有增量模式才真的落盘 */

/* ── AOF 写入：一条写命令的原始字节，只写本地文件 ──
   广播给从节点由"应用后钩子"负责（在 handler 执行完之后调），
   这样能保证"本地执行顺序 == 广播顺序"。 */
static void aof_append(const char *raw, size_t len)
{
    if (len == 0)
        return;

    if (g_aof_file_on && g_aof_fd >= 0) {
        if (kv_uring_write(g_aof_fd, raw, len) != 0)
            log_error("AOF 写入失败");
    }
}

int kv_write_hook_init(const char *aof_path, int enable_file)
{
    kv_set_aof_hook(aof_append);        /* 钩子永远注册（主从广播靠它） */

    /* ring 必须先起来：AOF 和 SAVE 的快照都要用它，和持久化模式无关 */
    if (kv_uring_init() != 0) {
        log_error("io_uring 初始化失败（需要内核 ≥ 5.1 且允许 io_uring）");
        return -1;
    }

    g_aof_file_on = enable_file;
    if (!enable_file) {
        log_info("持久化: 全量模式，AOF 不落盘（仅广播）");
        return 0;
    }

    g_aof_fd = open(aof_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_aof_fd < 0) {
        log_error("打开 AOF 失败: %s: %s", aof_path, strerror(errno));
        return -1;
    }

    log_info("持久化: 增量模式，AOF 落盘走 io_uring（fd=%d）", g_aof_fd);
    return 0;
}

/* ══════════════ 全量快照：二进制 key/value 数据集 ══════════════ */

#define DUMP_FLUSH_SIZE     (1024 * 1024)

typedef struct {
    int   fd;
    kvbuf buf;
} dump_ctx;

static void snap_put_u32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v & 0xffu);
    p[1] = (unsigned char)((v >> 8) & 0xffu);
    p[2] = (unsigned char)((v >> 16) & 0xffu);
    p[3] = (unsigned char)((v >> 24) & 0xffu);
}

static uint32_t snap_get_u32(const unsigned char *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

/* 遍历回调：写一条记录
   key_len | key | value_len | value */
static int snapshot_dump_one(char *k, char *v, void *arg)
{
    dump_ctx *c = (dump_ctx *)arg;
    size_t    klen = strlen(k);
    size_t    vlen = strlen(v);
    unsigned char head[4];

    if (klen == 0 || vlen == 0 ||
        klen > (size_t)KV_MAX_ARG_LEN || vlen > (size_t)KV_MAX_ARG_LEN)
        return -1;

    snap_put_u32(head, (uint32_t)klen);
    if (kvbuf_append(&c->buf, (const char *)head, sizeof(head)) != 0) return -1;
    if (kvbuf_append(&c->buf, k, klen) != 0) return -1;

    snap_put_u32(head, (uint32_t)vlen);
    if (kvbuf_append(&c->buf, (const char *)head, sizeof(head)) != 0) return -1;
    if (kvbuf_append(&c->buf, v, vlen) != 0) return -1;

    if (c->buf.len >= DUMP_FLUSH_SIZE) {
        if (kv_uring_write(c->fd, c->buf.p, c->buf.len) != 0)
            return -1;
        c->buf.len = 0;
    }
    return 0;
}

int kv_snapshot_save(const char *path)
{
    char     tmp[512];
    int      fd;
    dump_ctx ctx;
    int      rc;

    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        log_error("kv_snapshot_save: 打不开 %s: %s", tmp, strerror(errno));
        return -1;
    }

    ctx.fd = fd;
    kvbuf_init(&ctx.buf);

    rc = kv_store_foreach(snapshot_dump_one, &ctx);

    if (rc == 0 && ctx.buf.len > 0)
        rc = kv_uring_write(fd, ctx.buf.p, ctx.buf.len);
    if (rc == 0)
        rc = kv_uring_fsync(fd);

    kvbuf_destroy(&ctx.buf);
    close(fd);

    if (rc != 0) {
        remove(tmp);
        return -1;
    }

    if (rename(tmp, path) != 0) {
        log_error("kv_snapshot_save: rename 到 %s 失败: %s",
                  path, strerror(errno));
        remove(tmp);
        return -1;
    }

    log_info("快照已落盘: %s（io_uring）", path);
    return 0;
}

/* 在内存中的数据集 buf 上逐条解析并执行 SET */
static int snapshot_load_buf(const char *buf, size_t len,
                             kv_handler_fn handler)
{
    if (handler == NULL) return -1;

    const unsigned char *u = (const unsigned char *)buf;
    size_t off = 0;

    kvbuf tmp;
    kvbuf_init(&tmp);
    int rc = 0;
    char cmd[] = "SET";

    while (off < len) {
        if (len - off < 4) { rc = -1; break; }

        uint32_t klen = snap_get_u32(u + off);
        off += 4;

        if (klen == 0 || klen > (uint32_t)KV_MAX_ARG_LEN) { rc = -1; break; }
        if ((size_t)klen > len - off) { rc = -1; break; }

        const char *kbytes = buf + off;
        off += klen;

        if (len - off < 4) { rc = -1; break; }

        uint32_t vlen = snap_get_u32(u + off);
        off += 4;

        if (vlen == 0 || vlen > (uint32_t)KV_MAX_ARG_LEN) { rc = -1; break; }
        if ((size_t)vlen > len - off) { rc = -1; break; }

        const char *vbytes = buf + off;
        off += vlen;

        if (memchr(kbytes, '\0', klen) != NULL ||
            memchr(vbytes, '\0', vlen) != NULL) {
            rc = -1;
            break;
        }

        if (kvbuf_reserve(&tmp, (size_t)klen + (size_t)vlen + 2) != 0) {
            rc = -1;
            break;
        }

        char *key = tmp.p;
        char *val = tmp.p + klen + 1;
        memcpy(key, kbytes, klen);
        key[klen] = '\0';
        memcpy(val, vbytes, vlen);
        val[vlen] = '\0';

        char  *argv[3] = { cmd, key, val };
        size_t argvlen[3] = { 3, klen, vlen };
        char  response[64];

        /* 加载绕过 kvbuf_process，要手动更新 GET 应答缓冲上界 */
        kv_note_cmd_len((size_t)klen + (size_t)vlen + 64);

        if (handler(3, argv, argvlen, response, -1) < 0) {
            rc = -1;
            break;
        }
    }

    kvbuf_destroy(&tmp);
    return rc;
}

static int snapshot_load_read(int fd, size_t len, kv_handler_fn handler)
{
    char *buf = (char *)malloc(len);
    if (buf == NULL) {
        log_error("快照: 内存不足");
        return -1;
    }

    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, buf + got, len - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            log_error("快照: read 失败: %s", strerror(errno));
            free(buf);
            return -1;
        }
        if (n == 0) break;
        got += (size_t)n;
    }

    int rc;
    if (got != len) {
        log_error("快照: 文件读取不完整");
        rc = -1;
    } else {
        rc = snapshot_load_buf(buf, len, handler);
    }

    free(buf);
    return rc;
}

int kv_snapshot_load(const char *path, kv_handler_fn handler)
{
    if (path == NULL || handler == NULL) return -1;

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT) return 0;
        log_error("快照: 打不开 %s: %s", path, strerror(errno));
        return -1;
    }

    struct stat st;
    if (fstat(fd, &st) != 0) {
        log_error("快照: fstat %s 失败: %s", path, strerror(errno));
        close(fd);
        return -1;
    }

    if (st.st_size <= 0) {
        close(fd);
        return 0;          /* 空文件 = 空数据集 */
    }

    size_t len = (size_t)st.st_size;
    char *p = mmap(NULL, len, PROT_READ, MAP_PRIVATE, fd, 0);
    if (p == MAP_FAILED) {
        log_warn("快照: mmap 失败(%s)，回退到 read", strerror(errno));
        int rc = snapshot_load_read(fd, len, handler);
        close(fd);
        return rc;
    }

    int rc = snapshot_load_buf(p, len, handler);
    munmap(p, len);
    close(fd);
    return rc;
}

/* ══════════════ 加载：read 版（mmap 失败时回退用） ══════════════ */

int kv_load(const char *path, kv_handler_fn handler)
{
    FILE   *fp;
    kvbuf   rbuf, sbuf;
    char    buf[64 * 1024];
    size_t  n;
    int     rc = 0;

    fp = fopen(path, "rb");
    if (fp == NULL) {
        if (errno == ENOENT)
            return 0;                 /* 文件不存在 = 空数据集，不是错误 */
        log_error("kv_load: 打不开 %s: %s", path, strerror(errno));
        return -1;
    }

    kvbuf_init(&rbuf);
    kvbuf_init(&sbuf);

    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
        if (kvbuf_append(&rbuf, buf, n) != 0) { rc = -1; break; }

        sbuf.len = 0;                 /* 回放时的应答没意义，丢弃 */

        /* conn_fd 传 -1：本次不在任何连接上下文里 */
        if (kvbuf_process(&rbuf, &sbuf, handler, -1) != 0) { rc = -1; break; }
    }

    if (rc == 0 && ferror(fp))
        rc = -1;

    /* 文件尾部有残缺记录要报出来，不能静默当成"加载成功" */
    if (rc == 0 && rbuf.len > 0) {
        log_error("kv_load: %s 末尾有 %zu 字节不完整", path, rbuf.len);
        rc = -1;
    }

    kvbuf_destroy(&rbuf);
    kvbuf_destroy(&sbuf);
    fclose(fp);
    return rc;
}

/* ══════════════ 加载：mmap 版（主力） ══════════════
 *
 * 三个必须知道的点：
 *   ① 必须 MAP_PRIVATE + PROT_WRITE
 *      kvbuf_process 收尾时会 memmove rbuf（末尾有半帧时长度 > 0）。
 *      用 MAP_SHARED 会把快照文件就地改坏；用 PROT_READ-only 会 SIGSEGV。
 *   ② 那个 kvbuf 是"假"的：p 指向映射区，不归 malloc 管，
 *      所以绝对不能对它调 kvbuf_destroy。
 *   ③ 整份文件一次解析完，不循环 —— 映射区本来就在内存里。
 */
int kv_load_mmap(const char *path, kv_handler_fn handler)
{
    int         fd;
    struct stat st;
    char       *p;
    size_t      len;
    kvbuf       rbuf, sbuf;
    int         rc = 0;

    fd = open(path, O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT)
            return 0;                       /* 没文件 = 空数据集 */
        log_error("kv_load_mmap: 打不开 %s: %s", path, strerror(errno));
        return -1;
    }

    if (fstat(fd, &st) != 0) {
        log_error("kv_load_mmap: fstat %s 失败: %s", path, strerror(errno));
        close(fd);
        return -1;
    }

    if (st.st_size <= 0) {                  /* 空文件 = 空数据集 */
        close(fd);
        return 0;
    }

    len = (size_t)st.st_size;

    p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    if (p == MAP_FAILED) {
        log_warn("mmap 失败(%s)，回退到 read()", strerror(errno));
        close(fd);
        return kv_load(path, handler);      /* ★ 回退路径 */
    }

    /* 造一个"假 kvbuf"指向映射区 —— 后面不能 destroy 它 */
    rbuf.p   = p;
    rbuf.len = len;
    rbuf.cap = len;

    kvbuf_init(&sbuf);

    if (kvbuf_process(&rbuf, &sbuf, handler, -1) != 0)
        rc = -1;

    /* 文件尾部有残缺记录必须报出来，不能静默当成功 */
    if (rc == 0 && rbuf.len > 0) {
        log_error("kv_load_mmap: %s 末尾有 %zu 字节不完整", path, rbuf.len);
        rc = -1;
    }

    kvbuf_destroy(&sbuf);       /* 这个要释放 */
    munmap(p, len);             /* 这块不归 malloc 管，用 munmap */
    close(fd);

    if (rc == 0)
        log_info("已 mmap 加载 %s（%zu 字节）", path, len);

    return rc;
}