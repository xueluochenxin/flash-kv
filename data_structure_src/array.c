#include "array.h"
#include "kvmemctl.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include "kv_foreach.h"
#include <stddef.h>
struct kv_array_entry* kv_array=NULL;



int kv_array_create(struct kv_array_entry** kv_array)
{
*kv_array=kv_malloc(sizeof(struct kv_array_entry)*ARRAY_LENTH);
if(*kv_array==NULL)
{
    return -1;
}
memset(*kv_array,0,sizeof(struct kv_array_entry)*ARRAY_LENTH);
return 1;
}

int kv_array_distory(struct kv_array_entry* kv_array)
{
    for(int i=0;i<ARRAY_LENTH;++i)
    {
        if(kv_array[i].key!=NULL)
        {
            kv_free(kv_array[i].key);
        }
        if(kv_array[i].value!=NULL)
        {
            kv_free(kv_array[i].value);
        }
    }    
kv_free(kv_array);
return 1;
}

int kv_array_set(struct kv_array_entry* kv_array,char **msg,char* output)
{
/* key 已存在 → 只替换 value，不再新增一条 */
for(int i=0;i<ARRAY_LENTH;i++)
{
    if(kv_array[i].key!=NULL&&strcmp(kv_array[i].key,msg[1])==0)
    {
        char *value=kv_malloc(strlen(msg[2])+1);
        if(value==NULL)
        {
            sprintf(output,"WRONG\n");
            return -1;
        }
        strcpy(value,msg[2]);
        kv_free(kv_array[i].value);
        kv_array[i].value=value;
        sprintf(output,"OK\n");
        return 1;
    }
}
int index=0;
int issucces=0;
while(index<ARRAY_LENTH)
{
    if(kv_array[index].key==NULL)
    {
        issucces=1;
        break;        
    }
    index++;
}
if(issucces==0)
{
    //printf("array is full\n");
    sprintf(output,"WRONG\n");
    return -1; 
}
    kv_array[index].key = kv_malloc(strlen(msg[1]) + 1);
    if(kv_array[index].key==NULL)
    {
        sprintf(output,"WRONG\n");
        return -1;
    }
    kv_array[index].value = kv_malloc(strlen(msg[2]) + 1);
    if(kv_array[index].value==NULL)
    {
        kv_free(kv_array[index].key);
        kv_array[index].key = NULL;
        sprintf(output,"WRONG\n");
        return -1;
    }
    strcpy(kv_array[index].key, msg[1]);                     
    strcpy(kv_array[index].value, msg[2]);
sprintf(output,"OK\n");
    return 1;
}

int kv_array_get(struct kv_array_entry* kv_array,char **msg,char* output)
{
int index=0;
int success=0;
while(index<ARRAY_LENTH)
{
    if(kv_array[index].key != NULL &&strcmp(kv_array[index].key,msg[1])==0)
    {
        sprintf(output,"%s\n",kv_array[index].value);
        success=1;
        break;
    }
    index++;
}
if(success==1)
{
    return 1;
}
if(success==0)
{
    sprintf(output,"INEXIST\n");
    return -1;
}
    return -1;
}

int kv_array_del(struct kv_array_entry* kv_array,char **msg,char* output)
{
int index=0;
int success=0;
while(index<ARRAY_LENTH)
{
    if(kv_array[index].key != NULL &&strcmp(kv_array[index].key,msg[1])==0)
    {
        sprintf(output,"OK\n");
        kv_free(kv_array[index].key);
        kv_free(kv_array[index].value);
        kv_array[index].key=NULL;
        kv_array[index].value=NULL;
        success=1;
        break;
    }
    index++;
}
if(success)
{
    return 1;
}
if(success==0)
{
    sprintf(output,"INEXIST\n");
    return -1;
}
    return -1;
}


int kv_array_mod(struct kv_array_entry* kv_array,char **msg,char* output)
{
int index=0;
int success=0;
while(index<ARRAY_LENTH)
{
    if(kv_array[index].key != NULL &&strcmp(kv_array[index].key,msg[1])==0)
    {
        sprintf(output,"OK\n");
        kv_free(kv_array[index].value);
        kv_array[index].value = kv_malloc(strlen(msg[2]) + 1);
        strcpy(kv_array[index].value, msg[2]);
        success=1;
        break;
    }
    index++;
}
if(success==1)
{
    return 1;
}
if(success==0)
{
    sprintf(output,"INEXIST\n");
    return -1;
}
    return -1;
}

int kv_array_exist(struct kv_array_entry* kv_array,char **msg,char* output)
{
int index=0;
int success=0;
while(index<ARRAY_LENTH)
{
    if(kv_array[index].key != NULL &&strcmp(kv_array[index].key,msg[1])==0)
    {
        sprintf(output,"YES\n");
        success=1;
        break;
    }
    index++;
}
if(success==1)
{
    return 1;
}
if(success==0)
{
    sprintf(output,"NO\n");
    return -1;
}
    return -1;
}

/* 拷一份进引擎自己的内存 */
static char *arr_strdup(const char *s, size_t n)
{
    char *p = (char *)kv_malloc(n + 1);
    if (p == NULL) return NULL;
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

/* 线性扫描找下标，-1 = 没有 */
static int arr_find(const char *key)
{
    for (int i = 0; i < ARRAY_LENTH; i++)
        if (kv_array[i].key != NULL && strcmp(kv_array[i].key, key) == 0)
            return i;
    return -1;
}

int kvs_array_exec(int argc, char **argv, size_t *argvlen,
                   char *response, int conn_fd)
{
    (void)conn_fd;

    if (argc < 1 || argvlen[0] == 0)
        return kv_reply(response, "-INVALID\r\n", 10);

    /* ── SET ── */
    if (strcmp(argv[0], "SET") == 0) {
        if (argc != 3 || argvlen[1] == 0 || argvlen[2] == 0)
            return kv_reply(response, "-INVALID\r\n", 10);

        int idx = arr_find(argv[1]);

        if (idx >= 0) {                        /* 已存在：只换 value */
            char *v = arr_strdup(argv[2], argvlen[2]);
            if (v == NULL) return kv_reply(response, "-WRONG\r\n", 8);

            kv_free(kv_array[idx].value);
            kv_array[idx].value = v;
            return kv_reply(response, "+OK\r\n", 5);
        }

        int slot = -1;                         /* 找第一个空槽 */
        for (int i = 0; i < ARRAY_LENTH; i++)
            if (kv_array[i].key == NULL) { slot = i; break; }

        if (slot < 0)                          /* 表满 */
            return kv_reply(response, "-WRONG\r\n", 8);

        kv_array[slot].key   = arr_strdup(argv[1], argvlen[1]);
        kv_array[slot].value = arr_strdup(argv[2], argvlen[2]);

        if (kv_array[slot].key == NULL || kv_array[slot].value == NULL) {
            kv_free(kv_array[slot].key);
            kv_free(kv_array[slot].value);
            kv_array[slot].key   = NULL;
            kv_array[slot].value = NULL;
            return kv_reply(response, "-WRONG\r\n", 8);
        }

        return kv_reply(response, "+OK\r\n", 5);
    }

    /* ── GET ── */
    if (strcmp(argv[0], "GET") == 0) {
        if (argc != 2 || argvlen[1] == 0)
            return kv_reply(response, "-INVALID\r\n", 10);

        int idx = arr_find(argv[1]);
        if (idx < 0)
            return kv_reply(response, "$-1\r\n", 5);

        size_t vlen = strlen(kv_array[idx].value);
        int    hn   = snprintf(response, 24, "$%zu\r\n", vlen);
        if (hn <= 0 || hn >= 24)
            return kv_reply(response, "-WRONG\r\n", 8);

        memcpy(response + hn, kv_array[idx].value, vlen);
        memcpy(response + hn + vlen, "\r\n", 2);
        return hn + (int)vlen + 2;
    }

    /* ── DEL ── */
    if (strcmp(argv[0], "DEL") == 0) {
        if (argc != 2 || argvlen[1] == 0)
            return kv_reply(response, "-INVALID\r\n", 10);

        int idx = arr_find(argv[1]);
        if (idx < 0)
            return kv_reply(response, "-INEXIST\r\n", 10);

        kv_free(kv_array[idx].key);
        kv_free(kv_array[idx].value);
        kv_array[idx].key   = NULL;            /* 槽位清空，下次可复用 */
        kv_array[idx].value = NULL;

        return kv_reply(response, "+OK\r\n", 5);
    }

    /* ── MOD ── */
    if (strcmp(argv[0], "MOD") == 0) {
        if (argc != 3 || argvlen[1] == 0 || argvlen[2] == 0)
            return kv_reply(response, "-INVALID\r\n", 10);

        int idx = arr_find(argv[1]);
        if (idx < 0)
            return kv_reply(response, "-INEXIST\r\n", 10);

        char *v = arr_strdup(argv[2], argvlen[2]);
        if (v == NULL) return kv_reply(response, "-WRONG\r\n", 8);

        kv_free(kv_array[idx].value);
        kv_array[idx].value = v;
        return kv_reply(response, "+OK\r\n", 5);
    }

    /* ── EXIST ── */
    if (strcmp(argv[0], "EXIST") == 0) {
        if (argc != 2 || argvlen[1] == 0)
            return kv_reply(response, "-INVALID\r\n", 10);

        return kv_reply(response,
                        arr_find(argv[1]) >= 0 ? ":1\r\n" : ":0\r\n", 4);
    }

    return kv_reply(response, "-INVALID\r\n", 10);
}