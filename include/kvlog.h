#ifndef KV_LOG_H
#define KV_LOG_H

#define LOG_DEBUG 0
#define LOG_INFO  1
#define LOG_WARN  2
#define LOG_ERROR 3

extern int kvlog_level;

void kvlog_init(int level);
void kvlog_set_level(int level);
int  kvlog_get_level(void);

void kvlog_write(int level, const char *file, int line, const char *fmt, ...);
    //__attribute__((format(printf, 4, 5)));//让编译器按照 `printf` 的规则，
    //检查你的格式化字符串和后面可变参数是否匹配**，提前抓 `%s / %d` 这类写错的 bug。

/* ── 宏：级别不够就在原地判断掉，不产生函数调用 ── */
#define log_debug(...) \
    do { if (kvlog_level <= LOG_DEBUG) \
             kvlog_write(LOG_DEBUG, __FILE__, __LINE__, __VA_ARGS__); } while (0)

#define log_info(...) \
    do { if (kvlog_level <= LOG_INFO) \
             kvlog_write(LOG_INFO, __FILE__, __LINE__, __VA_ARGS__); } while (0)

#define log_warn(...) \
    do { if (kvlog_level <= LOG_WARN) \
             kvlog_write(LOG_WARN, __FILE__, __LINE__, __VA_ARGS__); } while (0)

/* ERROR 不判断级别：永远输出 */
#define log_error(...) \
    do { kvlog_write(LOG_ERROR, __FILE__, __LINE__, __VA_ARGS__); } while (0)

#endif