#include "kv_persist.h"

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>      /* fsync */

#include "kvbuf.h"
#include "kv_foreach.h"
#include "kv_repl.h"
#include <fcntl.h>       /* open  */
#include <sys/mman.h>    /* mmap / munmap */
#include <sys/stat.h>    /* fstat */
#include "kvlog.h"       /* log_info / log_warn / log_error */
#include <liburing.h>
static int   g_aof_file_on = 0;  
static struct io_uring g_ring;
static int g_fd    = -1;
static int g_ready = 0;

int kv_uring_open(const char *path)
{

    if (io_uring_queue_init(64, &g_ring, 0) != 0) {
        log_warn("io_uring_queue_init 失败(%s)", strerror(errno));
        return -1;                       /* 内核不支持/被禁 → 调用方回退 */
    }

    g_fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_fd < 0) {
        log_warn("io_uring 用的 fd 打不开: %s", strerror(errno));
        io_uring_queue_exit(&g_ring);
        return -1;
    }

    g_ready = 1;
    return 0;
}
int kv_uring_append(const char *buf, size_t len)
{
    if (!g_ready)
        return -1;

    size_t off = 0;

    while (off < len) {
        struct io_uring_sqe *sqe = io_uring_get_sqe(&g_ring);
        if (sqe == NULL)
            return -1;

        /* offset 传 -1：用文件当前偏移；配合 O_APPEND 就是追加写 */
        io_uring_prep_write(sqe, g_fd, buf + off,
                            (unsigned)(len - off), (unsigned long long)-1);

        if (io_uring_submit(&g_ring) < 0)
            return -1;

        struct io_uring_cqe *cqe = NULL;
        if (io_uring_wait_cqe(&g_ring, &cqe) < 0)
            return -1;

        int res = cqe->res;
        io_uring_cqe_seen(&g_ring, cqe);

        if (res <= 0)
            return -1;                   /* 负数是错误码；0 表示没写进去 */

        off += (size_t)res;
    }
    return 0;
}

void kv_uring_close(void)
{
    if (!g_ready)
        return;

    io_uring_queue_exit(&g_ring);
    close(g_fd);
    g_fd    = -1;
    g_ready = 0;
}

/* ── AOF 写入：一条写命令的原始字节，两个目的地 ──
   本地文件（主节点重启恢复）+ 所有从节点（主从同步）。 */
static void aof_append(const char *raw, size_t len)
{
    if (len == 0)
        return;

    if (g_aof_file_on) {
        if (kv_uring_append(raw, len) != 0)
            log_error("AOF 写入失败: %s", strerror(errno));
    }

    kv_repl_broadcast(raw, len);      /* 第二个目的地：从节点 */
}

int kv_write_hook_init(const char *aof_path, int enable_file)
{
    kv_set_aof_hook(aof_append);      /* 钩子永远注册（广播靠它） */

    g_aof_file_on = enable_file;
    if (!enable_file)
        return 0;                     /* 全量模式：只广播、不落盘 */

    if (kv_uring_open(aof_path) != 0) {
        log_error("io_uring 初始化失败（需要内核 ≥ 5.1 且允许 io_uring）");
        return -1;
    }

    log_info("AOF 落盘引擎: io_uring");
    return 0;
}



/* ── 遍历回调：把一条 kv 写成 SETB 命令 ──
   为什么用 SETB 而不是 SET：value 里可能有换行，只有带长度的格式才不会被撑破。 */
static int dump_one(char *k, char *v, void *arg)
{
    FILE  *fp   = (FILE *)arg;
    size_t klen = strlen(k);
    size_t vlen = strlen(v);

    if (fprintf(fp, "3\r\n3\r\nSET\r\n%zu\r\n", klen) < 0) return -1;
    if (fwrite(k, 1, klen, fp) != klen)                    return -1;
    if (fputs("\r\n", fp) == EOF)                          return -1;

    if (fprintf(fp, "%zu\r\n", vlen) < 0)                  return -1;
    if (vlen > 0 && fwrite(v, 1, vlen, fp) != vlen)        return -1;
    if (fputs("\r\n", fp) == EOF)                          return -1;

    return 0;
}

/* ── 全量落盘 ──
   写 tmp 再 rename：断电时要么是旧快照、要么是新快照，不会是"半个"。 */
int kv_dump(const char *path)
{
    char  tmp[512];
    FILE *fp;
    int   rc;

    snprintf(tmp, sizeof(tmp), "%s.tmp", path);

    fp = fopen(tmp, "wb");
    if (fp == NULL) {
        perror("fopen dump");
        return -1;
    }

    rc = kv_store_foreach(dump_one, fp);

    if (fflush(fp) != 0)                            rc = -1;  /* 用户态 → 内核 */
    if (rc == 0 && fsync(fileno(fp)) != 0)          rc = -1;  /* 内核 → 磁盘 */
    if (fclose(fp) != 0)                            rc = -1;

    if (rc != 0) {
        remove(tmp);
        return -1;
    }

    if (rename(tmp, path) != 0) {                   /* 原子替换 */
        perror("rename");
        remove(tmp);
        return -1;
    }
    return 0;
}
//kvdump函数梳理
/*
我们一开始拼出来的其实是 "data/snapshot.aof.tmp"
新建一个文件就是为了避免刚打开快照突然崩溃，然后数据全丢失了
所以我们创立了个临时文件出来，最后原子操作rename改名


三层缓冲
你的程序                   内核                    磁盘
┌──────────────┐      ┌──────────────┐      ┌──────────────┐
│ stdio 缓冲    │      │ 页缓存        │      │  物理盘片     │
│ (FILE* 内部)  │      │ (page cache) │      │              │
└──────────────┘      └──────────────┘      └──────────────┘
       │                     │                     │
       │  fflush()           │                     │
       └────────────────────→│                     │
                             │  fsync()            │
                             └────────────────────→│

kill -9：程序缓冲丢 → 必须 fflush
断电：内核页缓存丢 → 必须 fsync
*/
/* ── 从文件回放 ──
   核心：不写任何新的解析代码，整段丢给 kvbuf_process。 */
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
        perror("fopen load");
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
        fprintf(stderr, "kv_load: %s 末尾有 %zu 字节不完整\n", path, rbuf.len);
        rc = -1;
    }

    kvbuf_destroy(&rbuf);
    kvbuf_destroy(&sbuf);
    fclose(fp);
    return rc;
}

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

    if (fstat(fd, &st) != 0) //st用来接收文件信息
    {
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
        return kv_load(path, handler);      /*  回退路径 */
    }

    /* 造一个"假 kvbuf"指向映射区 —— 后面不能 destroy 它 */
    rbuf.p   = p;
    rbuf.len = len;
    rbuf.cap = len;

    kvbuf_init(&sbuf);

    /* conn_fd 传 -1：不在任何连接上下文里 */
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

    log_info("已 mmap 加载 %s（%zu 字节）", path, len);
    return rc;
}