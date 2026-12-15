#ifndef TEST_DATA_H
#define TEST_DATA_H

#include <stddef.h>

#define TEST_KEY_MAX        64
#define TEST_VAL_MAX        (64 * 1024)

#define TEST_N_FILL         100000
#define TEST_N_MORE         50000
#define TEST_N_TOTAL        (TEST_N_FILL + TEST_N_MORE)

#define TEST_SENTINEL1      "zzz_sentinel"//哨兵
#define TEST_SENTINEL2      "zzz_sentinel2"

/* 提前生成两篇测试文章；test_data_build_case 也会在需要时自动调用 */
void test_data_init(void);

/* 只生成 key，删除类测试使用 */
void test_data_build_key(int i, char *key, size_t *klen);

/* 生成第 i 条完整数据；key/val 缓冲由调用方提供 */
void test_data_build_case(int i,
                          char *key, size_t *klen,
                          char *val, size_t *vlen);

#endif /* TEST_DATA_H */