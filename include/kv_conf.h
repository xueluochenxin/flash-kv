#ifndef KV_CONF_H
#define KV_CONF_H

#include "kvlog.h"      


#define PERSIST_INCREMENTAL 1
#define PERSIST_SNAPSHOT    2

#define KV_CONF_PATH "config.json"
typedef struct {
    char listen_ip[32];     /* 绑定哪个网卡，0.0.0.0 = 全部 */
    int  listen_port;       /* 监听端口 */
    char address[32];      
} kvconf_node_t;

typedef struct {
    kvconf_node_t master;       
    kvconf_node_t slave;        
    int           log_level;    
    int           persist_mode; 
} kvconf_t;

/* 先填默认值（相当于"配置文件什么都没写"的结果） */
void kvconf_default(kvconf_t *c);

/* 读文件覆盖字段。缺的项保持默认值。
   返回 0 成功；-1 失败，原因用 kvconf_error() 取 */
int kvconf_load(const char *path, kvconf_t *c);

/* 最近一次失败原因 */
const char *kvconf_error(void);

#endif 