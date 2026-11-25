#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include "kv_conf.h" 

static char g_err[256];//错误信息


const char *kvconf_error(void)
{
    return g_err[0] ? g_err : "未知错误";
}

static void set_err(const char *fmt, ...)
    __attribute__((format(printf, 1, 2)));

static void set_err(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_err, sizeof(g_err), fmt, ap);
    va_end(ap);
}

static void set_str(char *dst, size_t sz, const char *src)
{
    snprintf(dst, sz, "%s", src);
}


void kvconf_default(kvconf_t *c)
{
    memset(c, 0, sizeof(*c));

    set_str(c->master.listen_ip, sizeof(c->master.listen_ip), "0.0.0.0");
    c->master.listen_port = 8888;
    set_str(c->master.address, sizeof(c->master.address), "127.0.0.1");

    set_str(c->slave.listen_ip, sizeof(c->slave.listen_ip), "0.0.0.0");
    c->slave.listen_port = 8889;
    set_str(c->slave.address, sizeof(c->slave.address), "127.0.0.1");

    c->log_level    = LOG_INFO;
    c->persist_mode = PERSIST_INCREMENTAL;
}


static const char *skip_space(const char *p)
{
    while (*p && isspace((unsigned char)*p)) p++;
    return p;
}


static char *read_whole_file(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        set_err("打不开配置文件 %s: %s", path, strerror(errno));
        return NULL;
    }

    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); set_err("%s", "fseek 失败"); return NULL; }
    long n = ftell(fp);
    if (n < 0) { fclose(fp); set_err("%s", "ftell 失败"); return NULL; }
    rewind(fp);

    char *buf = (char *)malloc((size_t)n + 1);
    if (!buf) { fclose(fp); set_err("%s", "内存不足"); return NULL; }

    size_t got = fread(buf, 1, (size_t)n, fp);
    buf[got] = '\0';
    fclose(fp);
    return buf;
}

/* 找 "名字": { —— 返回 { 之后的位置；找不到返回 NULL */
static const char *find_section(const char *text, const char *name)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", name);

    const char *p = strstr(text, pat);
    if (!p) return NULL;

    p = skip_space(p + strlen(pat));
    if (*p != ':') return NULL;

    p = skip_space(p + 1);
    if (*p != '{') return NULL;

    return p + 1;
}

/* 在段落里找 "键": —— 返回值的起点；撞到 } 就停，不越界到下一段 */
static const char *find_key(const char *scope, const char *key)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t plen = strlen(pat);

    const char *p = scope;
    while (*p && *p != '}') {
        if (strncmp(p, pat, plen) == 0) {
            const char *c = skip_space(p + plen);
            if (*c == ':')
                return skip_space(c + 1);
        }
        p++;
    }
    return NULL;
}


//返回 0 = 成功（或该键没写，保持默认值）
//返回 -1 = 写了但格式不对
static int read_str(const char *sec, const char *key, char *out, size_t outsz)
{
    const char *p = find_key(sec, key);
    if (!p) return 0;

    if (*p != '"') { set_err("配置项 %s 应该是字符串", key); return -1; }

    const char *q = strchr(p + 1, '"');
    if (!q) { set_err("配置项 %s 的字符串没有闭合", key); return -1; }

    size_t n = (size_t)(q - p - 1);
    if (n > outsz - 1) n = outsz - 1;
    memcpy(out, p + 1, n);
    out[n] = '\0';
    return 0;
}

static int read_int(const char *sec, const char *key, int *out)
{
    const char *p = find_key(sec, key);
    if (!p) return 0;

    if (!isdigit((unsigned char)*p) && *p != '-') {
        set_err("配置项 %s 应该是整数", key);
        return -1;
    }

    char *end = NULL;
    long v = strtol(p, &end, 10);
    if (end == p) { set_err("配置项 %s 应该是整数", key); return -1; }

    *out = (int)v;
    return 0;
}

/* 枚举：配置文件写字符串，结构体存整数。不认识的值算错误。 */
static int read_enum(const char *sec, const char *key,
                     const char *const *names, const int *vals, int n, int *out)
{
    char s[32] = {0};

    if (read_str(sec, key, s, sizeof(s)) != 0) return -1;
    if (s[0] == '\0') return 0;         /* 没写：保持默认 */

    for (int i = 0; i < n; i++) {
        if (strcmp(s, names[i]) == 0) { *out = vals[i]; return 0; }
    }
    set_err("配置项 %s 的值不合法: %s", key, s);
    return -1;
}


/* 读一个节点段（master / slave 共用同一份代码） */
static int read_node(const char *text, const char *sec_name, kvconf_node_t *n)
{
    const char *sec = find_section(text, sec_name);
    if (!sec) return 0;                 /* 段没写：保持默认 */

    if (read_str(sec, "listen_ip",   n->listen_ip, sizeof(n->listen_ip)) != 0) return -1;
    if (read_int(sec, "listen_port", &n->listen_port)                    != 0) return -1;
    if (read_str(sec, "address",     n->address, sizeof(n->address))     != 0) return -1;

    /* 结构合法性由解析器管：端口越界是"写错了"，不是"业务不合理" */
    if (n->listen_port < 1 || n->listen_port > 65535) {
        set_err("%s.listen_port 超出 1~65535: %d", sec_name, n->listen_port);
        return -1;
    }
    return 0;
}

int kvconf_load(const char *path, kvconf_t *c)
{
    char *text = read_whole_file(path);
    if (!text) return -1;

    const char *sec;
    int rc = -1;

    if (read_node(text, "master", &c->master) != 0) goto out;
    if (read_node(text, "slave",  &c->slave)  != 0) goto out;

    if ((sec = find_section(text, "log")) != NULL) {
        static const char *const NAMES[] = { "debug", "info", "warn", "error" };
        static const int         VALS [] = { LOG_DEBUG, LOG_INFO, LOG_WARN, LOG_ERROR };
        if (read_enum(sec, "level", NAMES, VALS, 4, &c->log_level) != 0) goto out;
    }

    if ((sec = find_section(text, "persist")) != NULL) {
        static const char *const NAMES[] = { "incremental", "snapshot" };
        static const int         VALS [] = { PERSIST_INCREMENTAL, PERSIST_SNAPSHOT };
        if (read_enum(sec, "mode", NAMES, VALS, 2, &c->persist_mode) != 0) goto out;
    }

    rc = 0;
out:
    free(text);
    return rc;
}