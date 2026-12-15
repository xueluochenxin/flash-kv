#include "test_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 拼接两篇测试文章用的重复段落 */
static const char *PARA =
    "DeepSeek Harness 的 KV 存储把分帧、分词、持久化分成三层，"
    "每一层都只认长度不认分隔符。\r\n"
    "\r\n"
    "The quick brown fox jumps over the lazy dog. "
    "0123456789 !@#$%^&*()_+-=[]{}|;:'\",.<>/?`~ \r\n";

/* i = 0..11 的 key 是固定值，12 以后是 k%05d */
static const char *const FIXED_KEYS[12] = {
    "article_a", "article_b", "my key", "k3", "k4", "k5",
    "cn_key", "k7", "k8", "  spaced key  ", "k10", "k11"
};

/* 0、1 是两篇长文章，运行时生成；2..11 是固定的小 value */
static const char *const FIXED_VALUES[12] = {
    NULL, NULL,
    "v2", "hello world", "line1\r\nline2", "line1\nline2",
    "中文值", "quote\"and'apos", "  padded  ", "v9", "INEXIST", "+OK"
};

static char  *g_art_a = NULL;
static size_t g_art_a_len = 0;
static char  *g_art_b = NULL;
static size_t g_art_b_len = 0;

static char *make_article(size_t target, size_t *out_len)
{
    size_t plen = strlen(PARA);
    size_t n    = target / plen + 1;
    char  *p    = (char *)malloc(n * plen + 1);

    if (p == NULL) {
        fprintf(stderr, "make_article: 内存不足\n");
        exit(1);
    }

    for (size_t i = 0; i < n; i++)
        memcpy(p + i * plen, PARA, plen);

    *out_len = n * plen;
    return p;
}

void test_data_init(void)
{
    if (g_art_a != NULL) return;

    g_art_a = make_article(4 * 1024,  &g_art_a_len);
    g_art_b = make_article(32 * 1024, &g_art_b_len);
}

static void copy_literal(char *dst, size_t *len, const char *s)
{
    size_t n = strlen(s);
    memcpy(dst, s, n);
    *len = n;
}

static void copy_bytes(char *dst, size_t *len, const char *s, size_t n)
{
    memcpy(dst, s, n);
    *len = n;
}

void test_data_build_key(int i, char *key, size_t *klen)
{
    if (i >= 0 && i < 12) {
        copy_literal(key, klen, FIXED_KEYS[i]);
    } else {
        *klen = (size_t)snprintf(key, TEST_KEY_MAX, "k%05d", i);
    }
}

void test_data_build_case(int i,
                          char *key, size_t *klen,
                          char *val, size_t *vlen)
{
    test_data_build_key(i, key, klen);

    if (i == 0) {
        if (g_art_a == NULL) test_data_init();
        copy_bytes(val, vlen, g_art_a, g_art_a_len);
    } else if (i == 1) {
        if (g_art_b == NULL) test_data_init();
        copy_bytes(val, vlen, g_art_b, g_art_b_len);
    } else if (i >= 2 && i < 12) {
        copy_literal(val, vlen, FIXED_VALUES[i]);
    } else {
        *vlen = (size_t)snprintf(val, TEST_VAL_MAX, "v%05d", i);
    }
}