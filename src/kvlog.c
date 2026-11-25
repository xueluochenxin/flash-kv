#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>

#include "kvlog.h"

int kvlog_level = LOG_INFO;
static const char *const LEVEL_NAME[] = { "DEBUG", "INFO", "WARN", "ERROR" };
void kvlog_init(int level)      { kvlog_level = level; }
void kvlog_set_level(int level) { kvlog_level= level; }
int  kvlog_get_level(void)          { return kvlog_level; }
void kvlog_write(int level, const char *file, int line, const char *fmt, ...)
{
    if (level < LOG_DEBUG || level > LOG_ERROR) level = LOG_ERROR;
        /* 时间戳：演示时"插入 10w 用了多久"靠它取证 */
    char ts[32];
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);

    /* 只打文件名，不打全路径 —— 否则每行前面都是一长串目录 */
    const char *base = strrchr(file, '/');
    base = base ? base + 1 : file;

    fprintf(stderr, "[%s] [%-5s] %s:%d  ", ts, LEVEL_NAME[level], base, line);

    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);

    fputc('\n', stderr);
}