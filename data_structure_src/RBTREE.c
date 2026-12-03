#include "RBTREE.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "kvmemctl.h"
#include "kv_foreach.h"
// 全局变量
rbtree *T = NULL;
/* ---------- 内部函数:全部 static,不污染全局符号表 ---------- */
static void RBTREE_left_rotate(rbtree *T, rbtree_node *x);
static void RBTREE_right_rotate(rbtree *T, rbtree_node *x);
static void RBTREE_insert_fixup(rbtree *T, rbtree_node *z);
static void RBTREE_transplant(rbtree *T, rbtree_node *u, rbtree_node *v);
static void RBTREE_delete_fixup(rbtree *T, rbtree_node *x);
static void RBTREE_free_all(rbtree *T, rbtree_node *node);
static int RBTREE_check_rec(rbtree *T, rbtree_node *n, int black_height, int *out_bh);

/* ==================== 创建与销毁 ==================== */

rbtree *RBTREE_create(void)
{
    rbtree *T = (rbtree *)kv_malloc(sizeof(rbtree));
    if (T == NULL)
        return NULL;

    /* FIX:原来写成 (rbtree*)malloc(...) 强转类型错误,应为 rbtree_node* */
    T->nil = (rbtree_node *)kv_malloc(sizeof(rbtree_node));
    if (T->nil == NULL)
    {
        kv_free(T);
        return NULL;
    }

    T->nil->node.color = BLACK;
    T->nil->node.left = T->nil;
    T->nil->node.right = T->nil;
    T->nil->node.parent = NULL;
    T->nil->key = NULL;
    T->nil->value = NULL;
    T->root = T->nil;
    return T;
}

/* 释放所有业务节点(不含哨兵和树本身) */
static void RBTREE_free_all(rbtree *T, rbtree_node *node)
{
    if (node == T->nil)
        return;
    RBTREE_free_all(T, node->node.left);
    RBTREE_free_all(T, node->node.right);
    kv_free(node->key);
    kv_free(node->value);
    kv_free(node); /* free节点和key value*/
}

void RBTREE_destroy(rbtree *T)
{
    if (T == NULL)
        return;
    RBTREE_free_all(T, T->root);
    kv_free(T->nil);
    kv_free(T);
}

void rbtree_clear(rbtree *T)
{
    if (T == NULL)
        return;

    RBTREE_free_all(T, T->root);   /* 复用已有的递归释放，只释放业务节点 */
    T->root = T->nil;              /* 根指回哨兵 = 空树 */
}
/* ==================== 查找 ==================== */

rbtree_node *RBTREE_search(rbtree *T, KEY_TYPE key)
{
    rbtree_node *x;

    if (T == NULL || key == NULL)
        return NULL;
    x = T->root;
    while (x != T->nil)
    {
        int c = strcmp(key, x->key);
        if (c == 0)
            return x;
        x = (c < 0) ? x->node.left : x->node.right;
    }
    return NULL;
}

/* ==================== 旋转 ==================== */

static void RBTREE_left_rotate(rbtree *T, rbtree_node *x)
{
    rbtree_node *y = x->node.right;

    /* 1. y 的左孩子挂到 x 的右边 */
    x->node.right = y->node.left;
    if (y->node.left != T->nil)
        y->node.left->node.parent = x;

    /* 2. y 接管 x 的父节点位置 */
    y->node.parent = x->node.parent;
    if (x->node.parent == T->nil)
        T->root = y;
    else if (x == x->node.parent->node.left)
        x->node.parent->node.left = y;
    else
        x->node.parent->node.right = y;

    /* 3. x 成为 y 的左孩子 */
    y->node.left = x;
    x->node.parent = y;
}

static void RBTREE_right_rotate(rbtree *T, rbtree_node *x)
{
    rbtree_node *y = x->node.left;

    x->node.left = y->node.right;
    if (y->node.right != T->nil)
        y->node.right->node.parent = x;

    y->node.parent = x->node.parent;
    if (x->node.parent == T->nil)
        T->root = y;
    else if (x == x->node.parent->node.right)
        x->node.parent->node.right = y;
    else
        x->node.parent->node.left = y;

    y->node.right = x;
    x->node.parent = y;
}

/* ==================== 插入 ==================== */

static void RBTREE_insert_fixup(rbtree *T, rbtree_node *z)
{
    while (z->node.parent->node.color == RED)
    {
        rbtree_node *parent = z->node.parent;
        rbtree_node *grand = parent->node.parent;

        /* ============ 左边分支 (L) ============ */
        if (parent == grand->node.left)
        {
            rbtree_node *uncle = grand->node.right;

            if (uncle->node.color == RED)
            { /* 叔叔红 → 变色上抛 */
                uncle->node.color = BLACK;
                parent->node.color = BLACK;
                grand->node.color = RED;
                z = grand;
                continue;
            }

            /* 叔叔黑 → 旋转 */
            if (z == parent->node.right)
            { /* LR:先左旋折直 */
                z = parent;
                RBTREE_left_rotate(T, z);
                parent = z->node.parent; /* 旋转后重新定位 */
                grand = parent->node.parent;
            }
            /* LL:对祖父右旋 */
            parent->node.color = BLACK;
            grand->node.color = RED;
            RBTREE_right_rotate(T, grand);
        }
        /* ============ 右边分支 (R) ============ */
        else
        {
            rbtree_node *uncle = grand->node.left;

            if (uncle->node.color == RED)
            { /* 叔叔红 → 变色上抛 */
                uncle->node.color = BLACK;
                parent->node.color = BLACK;
                grand->node.color = RED;
                z = grand;
                continue;
            }

            /* 叔叔黑 → 旋转 */
            if (z == parent->node.left)
            { /* RL:先右旋折直 */
                z = parent;
                RBTREE_right_rotate(T, z);
                parent = z->node.parent;
                grand = parent->node.parent;
            }
            /* RR:对祖父左旋 */
            parent->node.color = BLACK;
            grand->node.color = RED;
            RBTREE_left_rotate(T, grand);
        }
    }

    T->root->node.color = BLACK; /* 根永远为黑 */
}

int RBTREE_insert(rbtree *T, rbtree_node *z)
{
    if (T == NULL || z == NULL || z->key == NULL)
        return -1;

    rbtree_node *y = T->nil;
    rbtree_node *x = T->root;

    /* 1. BST 查找插入位置 */
    while (x != T->nil)
    {
        y = x;
        int c = strcmp(z->key, x->key);
        if (c < 0)
            x = x->node.left;
        else if (c > 0)
            x = x->node.right;
        else
            return -1; /* key 已存在,由上层处理 */
    }

    /* 2. 挂到 y 下面 */
    z->node.parent = y;
    if (y == T->nil)
        T->root = z;
    else if (strcmp(z->key, y->key) < 0)
        y->node.left = z;
    else
        y->node.right = z;

    /* 3. 新节点一定是红色,两个 nil 孩子 */
    z->node.left = T->nil;
    z->node.right = T->nil;
    z->node.color = RED;

    /* 4. 修复 */
    RBTREE_insert_fixup(T, z);
    return 0;
}

/* ==================== 删除 ==================== */

static void RBTREE_transplant(rbtree *T, rbtree_node *u, rbtree_node *v)
{
    if (u->node.parent == T->nil)
        T->root = v;
    else if (u == u->node.parent->node.left)
        u->node.parent->node.left = v;
    else
        u->node.parent->node.right = v;

    /* 即使 v 是 nil,也要把 nil 的 parent 指向 u 的 parent,
       这样双黑修复时能通过 nil->parent 找到兄弟节点 */
    v->node.parent = u->node.parent;
}

int RBTREE_delete(rbtree *T, KEY_TYPE key)
{
    rbtree_node *z;

    if (T == NULL || key == NULL)
        return -1;

    z = T->root;
    while (z != T->nil)
    {
        int c = strcmp(key, z->key);
        if (c == 0)
            break;
        z = (c < 0) ? z->node.left : z->node.right;
    }
    if (z == T->nil)
        return -1; /* 没找到 */

    rbtree_node *y = z; /* 真正被物理摘除的节点 */
    color_t y_original_color = y->node.color;
    rbtree_node *x; /* 顶替 y 位置的孩子(可能是 nil) */

    if (z->node.left == T->nil)
    {
        x = z->node.right;
        RBTREE_transplant(T, z, z->node.right);
    }
    else if (z->node.right == T->nil)
    {
        x = z->node.left;
        RBTREE_transplant(T, z, z->node.left);
    }
    else
    {
        /* 两个孩子:找右子树最小节点作为后继 */
        y = z->node.right;
        while (y->node.left != T->nil)
            y = y->node.left;

        y_original_color = y->node.color;
        x = y->node.right; /* 后继没有左孩子 */

        if (y->node.parent == z)
        {
            x->node.parent = y; /* 让 nil 指向 y */
            z->node.right = y;  /* FIX:原来漏了这一步,y 没接上 z 的右孩子,
                                   移动 z 的右子树整体丢失(树被破坏) */
        }
        else
        {
            RBTREE_transplant(T, y, y->node.right);
            y->node.right = z->node.right;
            y->node.right->node.parent = y;
        }
        RBTREE_transplant(T, z, y);
        y->node.left = z->node.left;
        y->node.left->node.parent = y;
        y->node.color = z->node.color;
        /* FIX:原本物理摘除的 y 是红色时,其两个黑色 nil 孩子中
           有一个的 parent 还指着已被 free 的 z(悬空指针,
           双黑修复经 nil->parent 找兄弟时会 use-after-free),
           统一重新指向 y */
        z->node.left->node.parent = y;
        /* 后继 y 本身就是 z 的右孩子时,z->right 已经是 y;
         * 再执行 z->right->parent = y 会把 y 的 parent 指成自己。 */
        if (z->node.right != y)
        {
            z->node.right->node.parent = y;
        }
    }

    if (y_original_color == BLACK) /* 黑高被破坏,需要修复 */
        RBTREE_delete_fixup(T, x);

    kv_free(z);
    return 0;
}

static void RBTREE_delete_fixup(rbtree *T, rbtree_node *x)
{
    /* 只有 x 是黑(或 nil)且不是根时,才存在双黑问题 */
    while (x != T->root && x->node.color == BLACK)
    {
        /* ============ 左侧分支 ============ */
        if (x == x->node.parent->node.left)
        {
            rbtree_node *w = x->node.parent->node.right; /* 兄弟 */

            if (w->node.color == RED)
            { /* 情况 1:兄弟红 */
                w->node.color = BLACK;
                x->node.parent->node.color = RED;
                RBTREE_left_rotate(T, x->node.parent);
                w = x->node.parent->node.right;
            }

            if (w->node.left->node.color == BLACK && /* 情况 2:兄弟黑,两侄黑 */
                w->node.right->node.color == BLACK)
            {
                w->node.color = RED;
                x = x->node.parent;
                continue;
            }

            if (w->node.right->node.color == BLACK)
            { /* 情况 3:右侄黑,左侄红 */
                w->node.left->node.color = BLACK;
                w->node.color = RED;
                RBTREE_right_rotate(T, w);
                w = x->node.parent->node.right;
            }

            /* 情况 4:右侄红 */
            w->node.color = x->node.parent->node.color;
            x->node.parent->node.color = BLACK;
            w->node.right->node.color = BLACK;
            RBTREE_left_rotate(T, x->node.parent);
            x = T->root;
        }
        /* ============ 右侧分支 ============ */
        else
        {
            rbtree_node *w = x->node.parent->node.left; /* 兄弟 */

            if (w->node.color == RED)
            { /* 情况 1 */
                w->node.color = BLACK;
                x->node.parent->node.color = RED;
                RBTREE_right_rotate(T, x->node.parent);
                w = x->node.parent->node.left;
            }

            if (w->node.left->node.color == BLACK && /* 情况 2 */
                w->node.right->node.color == BLACK)
            {
                w->node.color = RED;
                x = x->node.parent;
                continue;
            }

            if (w->node.left->node.color == BLACK)
            { /* 情况 3 */
                w->node.right->node.color = BLACK;
                w->node.color = RED;
                RBTREE_left_rotate(T, w);
                w = x->node.parent->node.left;
            }

            /* 情况 4 */
            w->node.color = x->node.parent->node.color;
            x->node.parent->node.color = BLACK;
            w->node.left->node.color = BLACK;
            RBTREE_right_rotate(T, x->node.parent);
            x = T->root;
        }
    }

    x->node.color = BLACK; /* 脱离双黑,染黑 */
}

/* ==================== 校验与打印 ==================== */

/* 返回 0 表示合法;*out_bh 记录该子树黑高(不含 nil)。
 * bh < 0 表示首次调用,尚未确定基准黑高。 */
static int RBTREE_check_rec(rbtree *T, rbtree_node *n, int bh, int *out_bh)
{
    if (n == T->nil)
    {
        if (bh < 0)
        {
            *out_bh = 1;
            return 1;
        } /* 空树黑高 1(计入哨兵) */
        /* FIX:原来在这里拿 *out_bh(调用方尚未初始化的 lh/rh)与 1 比较,
           未初始化读 + 错误基准导致合法树也判 0;nil 分支只要登记基准即可,
           黑高一致性由父节点用左右子树的 lh/rh 比较 */
        *out_bh = 1;
        return 1;
    }

    /* 性质 3:红节点的两个孩子必须是黑 */
    if (n->node.color == RED)
    {
        if (n->node.left->node.color == RED)
            return 0;
        if (n->node.right->node.color == RED)
            return 0;
    }

    /* 性质:左子树 key < n->key < 右子树 key */
    if (n->node.left != T->nil &&
        strcmp(n->node.left->key, n->key) >= 0)
        return 0;
    if (n->node.right != T->nil &&
        strcmp(n->node.right->key, n->key) <= 0)
        return 0;

    int lh = -1, rh = -1;
    if (!RBTREE_check_rec(T, n->node.left, bh, &lh))
        return 0;
    if (!RBTREE_check_rec(T, n->node.right, bh, &rh))
        return 0;
    if (lh != rh)
        return 0; /* 黑高必须相等 */

    int black = lh + (n->node.color == BLACK ? 1 : 0);
    if (bh >= 0 && *out_bh != black)
        return 0; /* 与上层基准比较 */
    *out_bh = black;
    return 1;
}

int RBTREE_check(rbtree *T)
{
    if (T == NULL)
        return 0;
    if (T->nil->node.color != BLACK)
        return 0; /* 哨兵必须是黑 */

    /* 性质 2:根必须是黑 */
    if (T->root != T->nil && T->root->node.color != BLACK)
        return 0;
    if (T->root != T->nil && T->root->node.parent != T->nil)
        return 0;

    int bh = -1;
    if (!RBTREE_check_rec(T, T->root, -1, &bh))
        return 0;

    /* 全树所有 nil 的 parent 应指向有效位置(不强校验,避免误报) */
    return 1;
}

void RBTREE_inorder(rbtree *T, rbtree_node *node)
{
    if (T == NULL || node == T->nil)
        return;
    RBTREE_inorder(T, node->node.left);
    printf("%s ", node->key != NULL ? node->key : "(null)");
    RBTREE_inorder(T, node->node.right);
}


/* 中序遍历：左 → 根 → 右 */
static int rb_walk(rbtree *t, rbtree_node *x, kv_visit_fn fn, void *arg)
{
    if (x == NULL || x == t->nil)
        return 0;

    int rc = rb_walk(t, x->node.left, fn, arg);
    if (rc != 0)
        return rc;

    rc = fn(x->key, x->value, arg);
    if (rc != 0)
        return rc;

    return rb_walk(t, x->node.right, fn, arg);
}

int kvs_rbtree_foreach(kv_visit_fn fn, void *arg)
{
    if (T == NULL || fn == NULL)
        return -1;

    return rb_walk(T, T->root, fn, arg);
}


//
/* 拷一份进引擎自己的内存：rbtree 不帮你拷 */
static char *rb_strdup(const char *s, size_t n)
{
    char *p = (char *)kv_malloc(n + 1);
    if (p == NULL) return NULL;
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

int kvs_rbtree_exec(int argc, char **argv, size_t *argvlen,
                    char *response, int conn_fd)
{
    (void)conn_fd;

    if (argc < 1 || argvlen[0] == 0)
        return kv_reply(response, "-INVALID\r\n", 10);

    /* ── SET：存在就换 value，不存在就建节点 ── */
    if (strcmp(argv[0], "SET") == 0) {
        if (argc != 3 || argvlen[1] == 0 || argvlen[2] == 0)
            return kv_reply(response, "-INVALID\r\n", 10);

        rbtree_node *n = RBTREE_search(T, argv[1]);

        if (n != NULL) {                       /* 已存在：只换 value */
            char *v = rb_strdup(argv[2], argvlen[2]);
            if (v == NULL) return kv_reply(response, "-WRONG\r\n", 8);

            kv_free(n->value);
            n->value = v;
            return kv_reply(response, "+OK\r\n", 5);
        }

        /* 新 key：节点、key、value 三份都要自己申请 */
        rbtree_node *z = (rbtree_node *)kv_malloc(sizeof(rbtree_node));
        if (z == NULL) return kv_reply(response, "-WRONG\r\n", 8);

        z->key   = rb_strdup(argv[1], argvlen[1]);
        z->value = rb_strdup(argv[2], argvlen[2]);

        if (z->key == NULL || z->value == NULL) {
            kv_free(z->key);
            kv_free(z->value);
            kv_free(z);
            return kv_reply(response, "-WRONG\r\n", 8);
        }

        if (RBTREE_insert(T, z) != 0) {        /* 理论上进不来，保险 */
            kv_free(z->key);
            kv_free(z->value);
            kv_free(z);
            return kv_reply(response, "-WRONG\r\n", 8);
        }

        return kv_reply(response, "+OK\r\n", 5);
    }

    /* ── GET ── */
    if (strcmp(argv[0], "GET") == 0) {
        if (argc != 2 || argvlen[1] == 0)
            return kv_reply(response, "-INVALID\r\n", 10);

        rbtree_node *n = RBTREE_search(T, argv[1]);
        if (n == NULL)
            return kv_reply(response, "$-1\r\n", 5);

        size_t vlen = strlen(n->value);
        int    hn   = snprintf(response, 24, "$%zu\r\n", vlen);
        if (hn <= 0 || hn >= 24)
            return kv_reply(response, "-WRONG\r\n", 8);

        memcpy(response + hn, n->value, vlen);
        memcpy(response + hn + vlen, "\r\n", 2);
        return hn + (int)vlen + 2;
    }

    /* ── DEL：delete 只释放节点，key/value 得自己释放 ── */
    if (strcmp(argv[0], "DEL") == 0) {
        if (argc != 2 || argvlen[1] == 0)
            return kv_reply(response, "-INVALID\r\n", 10);

        rbtree_node *n = RBTREE_search(T, argv[1]);
        if (n == NULL)
            return kv_reply(response, "-INEXIST\r\n", 10);

        char *k = n->key;          /* 先存下来，delete 之后节点就没了 */
        char *v = n->value;

        if (RBTREE_delete(T, argv[1]) != 0)
            return kv_reply(response, "-INEXIST\r\n", 10);

        kv_free(k);
        kv_free(v);

        return kv_reply(response, "+OK\r\n", 5);
    }

    /* ── MOD ── */
    if (strcmp(argv[0], "MOD") == 0) {
        if (argc != 3 || argvlen[1] == 0 || argvlen[2] == 0)
            return kv_reply(response, "-INVALID\r\n", 10);

        rbtree_node *n = RBTREE_search(T, argv[1]);
        if (n == NULL)
            return kv_reply(response, "-INEXIST\r\n", 10);

        char *v = rb_strdup(argv[2], argvlen[2]);
        if (v == NULL) return kv_reply(response, "-WRONG\r\n", 8);

        kv_free(n->value);
        n->value = v;
        return kv_reply(response, "+OK\r\n", 5);
    }

    /* ── EXIST ── */
    if (strcmp(argv[0], "EXIST") == 0) {
        if (argc != 2 || argvlen[1] == 0)
            return kv_reply(response, "-INVALID\r\n", 10);

        return kv_reply(response,
                        RBTREE_search(T, argv[1]) != NULL ? ":1\r\n" : ":0\r\n", 4);
    }

    return kv_reply(response, "-INVALID\r\n", 10);
}