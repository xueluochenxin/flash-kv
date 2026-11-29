#ifndef ARRAY_H
#define ARRAY_H
struct kv_array_entry
{
    char* key;
    char* value;
};
#include <stddef.h>
#define ARRAY_LENTH 1024

extern struct kv_array_entry* kv_array;

int kv_array_create(struct kv_array_entry** kv_array);
int kv_array_distory(struct kv_array_entry* kv_array);
int kv_array_set(struct kv_array_entry* kv_array,char **msg,char* output);
int kv_array_get(struct kv_array_entry* kv_array,char **msg,char* output);
int kv_array_del(struct kv_array_entry* kv_array,char **msg,char* output);
int kv_array_mod(struct kv_array_entry* kv_array,char **msg,char* output);
int kv_array_exist(struct kv_array_entry* kv_array,char **msg,char* output);
int kvs_array_exec(int argc, char **argv, size_t *argvlen,
                   char *response, int conn_fd);



#endif