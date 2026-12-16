#include "test_data.h"

#include <stdio.h>
#include <string.h>

/* article_a 的 value：
   中文句子、空行、英文句子，各一份；末尾不加换行。
   英文句末原来 ~ 后面用于接 CRLF 的空格已去掉。 */
static const char ARTICLE_A[] =
    "DeepSeek Harness 的 KV 存储把分帧、分词、持久化分成三层，"
    "每一层都只认长度不认分隔符。\r\n"
    "\r\n"
    "The quick brown fox jumps over the lazy dog. "
    "0123456789 !@#$%^&*()_+-=[]{}|;:'\",.<>/?`~";

/* article_b 的 value：
   标题 + 三段正文，标题和段落之间、各段之间各空一行；
   中英文、数字、标点、符号保持原样；末尾不加换行。 */
static const char ARTICLE_B[] =
    "My Code Test 小文章\r\n"
    "\r\n"
    "今天我在做一个 simple code test，主要想看看程序能不能正确读取 mixed Chinese and English text。"
    "这个 test 不复杂，但是需要一些中文、English words、numbers like 12345，"
    "还有一些 punctuation：逗号、句号、问号？"
    "当然，也可以有 simple symbols like @、#、$。\r\n"
    "\r\n"
    "我打开 editor，写了一句：“Hello 世界，this is a test.” "
    "然后 run 一下，看看 output 是否 normal。"
    "如果 result 正确，说明 text processing 基本 OK；"
    "如果 not correct，我就 check 一下 encoding、spaces 和 line breaks。\r\n"
    "\r\n"
    "总之，这是一篇很 simple 的 mixed-language article，"
    "用来做 code testing 应该够用了。Good luck!";

/* i = 0..11 的 key 是固定值，12 以后是 k%05d */
static const char *const FIXED_KEYS[12] = {
    "article_a", "article_b", "my key", "k3", "k4", "k5",
    "cn_key", "k7", "k8", "  spaced key  ", "k10", "k11"
};

/* 0、1 直接使用上面的 ARTICLE_A、ARTICLE_B；2..11 是固定的小 value */
static const char *const FIXED_VALUES[12] = {
    NULL, NULL,
    "v2", "hello world", "line1\r\nline2", "line1\nline2",
    "中文值", "quote\"and'apos", "  padded  ", "v9", "INEXIST", "+OK"
};

static void copy_literal(char *dst, size_t *len, const char *s)
{
    size_t n = strlen(s);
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
        size_t n = sizeof(ARTICLE_A) - 1;
        memcpy(val, ARTICLE_A, n);
        *vlen = n;
    } else if (i == 1) {
        size_t n = sizeof(ARTICLE_B) - 1;
        memcpy(val, ARTICLE_B, n);
        *vlen = n;
    } else if (i >= 2 && i < 12) {
        copy_literal(val, vlen, FIXED_VALUES[i]);
    } else {
        *vlen = (size_t)snprintf(val, TEST_VAL_MAX, "v%05d", i);
    }
}