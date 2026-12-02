#include "kv_persist.h"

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
#include "kv_repl.h"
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

/* 一条写命令的原始字节：两个目的地
     ① 本地 AOF（按持久化模式决定写不写）
     ② 所有从节点（永远广播） */
static void aof_append(const char *raw, size_t len)
{
    if (len == 0)
        return;

    if (g_aof_file_on && g_aof_fd >= 0) {
        if (kv_uring_write(g_aof_fd, raw, len) != 0)
            log_error("AOF 写入失败");
    }

    kv_repl_broadcast(raw, len);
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

/* ══════════════ 全量落盘（SAVE） ══════════════ */

#define DUMP_FLUSH_SIZE (1024 * 1024)   /* 攒够 1MB 就写一次，内存占用有界 */

typedef struct {
    int   fd;
    kvbuf buf;
} dump_ctx;

/* 遍历回调：把一条 kv 拼成一帧 SET，攒够一块就 uring 写一次。
   返回非 0 会让遍历提前终止。 */
static int dump_one(char *k, char *v, void *arg)
{
    dump_ctx *c = (dump_ctx *)arg;
    char      head[64];
    size_t    klen = strlen(k);
    size_t    vlen = strlen(v);
    int       hn;

    hn = snprintf(head, sizeof(head), "3\r\n3\r\nSET\r\n%zu\r\n", klen);
    if (hn <= 0) return -1;

    if (kvbuf_append(&c->buf, head, (size_t)hn) != 0) return -1;
    if (kvbuf_append(&c->buf, k, klen) != 0)          return -1;
    if (kvbuf_append(&c->buf, "\r\n", 2) != 0)        return -1;

    hn = snprintf(head, sizeof(head), "%zu\r\n", vlen);
    if (hn <= 0) return -1;

    if (kvbuf_append(&c->buf, head, (size_t)hn) != 0) return -1;
    if (kvbuf_append(&c->buf, v, vlen) != 0)          return -1;
    if (kvbuf_append(&c->buf, "\r\n", 2) != 0)        return -1;

    if (c->buf.len >= DUMP_FLUSH_SIZE) {
        if (kv_uring_write(c->fd, c->buf.p, c->buf.len) != 0)
            return -1;
        c->buf.len = 0;      /* 同步写：数据已进页缓存，可安全复用这块内存 */
    }
    return 0;
}

/*
 * 全量落盘：tmp + fsync + rename，全程 io_uring。
 *   - 写的是 tmp 文件，断电/崩溃时只会留下一个 tmp，正式快照不动
 *   - fsync 必须在 rename 之前：反了会得到"名字是新的、内容是空的"快照
 */
int kv_dump(const char *path)
{
    char     tmp[512];
    int      fd;
    dump_ctx ctx;
    int      rc;

    snprintf(tmp, sizeof(tmp), "%s.tmp", path);

    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        log_error("kv_dump: 打不开 %s: %s", tmp, strerror(errno));
        return -1;
    }

    ctx.fd = fd;
    kvbuf_init(&ctx.buf);

    /* 遍历期间不 yield，所以拼出来的是"一个瞬间的一致状态" */
    rc = kv_store_foreach(dump_one, &ctx);

    /* 最后不满一块的尾巴 */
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
        log_error("kv_dump: rename 到 %s 失败: %s", path, strerror(errno));
        remove(tmp);
        return -1;
    }

    log_info("快照已落盘: %s（io_uring）", path);
    return 0;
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