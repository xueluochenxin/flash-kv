# ════════════════════════════════════════════════════════════════
#  kvstore —— 纯 C 的 TCP KV 存储服务器
#
#  用法：
#    make                      默认 SKIPLIST_S + 内存池，一次产出 6 个二进制
#    make STORE=HASH_S         换存储引擎（ARRAY_S / RBTREE_S / HASH_S / SKIPLIST_S）
#    make ALLOC=stdlib         换内存分配器（pool / stdlib / jemalloc）
#    make flash_kv             只编主节点（快速迭代）
#    make test                 只编 test/ 下的 testcase
#    make clean                删全部产物
#
#  ⚠️ 换 STORE 或 ALLOC 之前必须先 make clean：
#     make 只看文件时间戳，不知道你改了变量，会认为"已是最新"什么都不做。
#
#  网络层：只用 ntyco。
#  持久化：落盘走 io_uring（需要 liburing-dev），加载走 mmap。
# ════════════════════════════════════════════════════════════════

CC     ?= gcc
CFLAGS ?= -std=gnu11 -g -O0 -Wall -Wextra

# ── 目录 ──────────────────────────────────────────────────────
SRC_DIR     := src
NET_DIR     := src/net
DS_DIR      := data_structure_src
INFRA_DIR   := infrascture_src
NTYCO_DIR   := ntyco
INCLUDE_DIR := include
SLAVE_DIR   := secondary_node
TEST_DIR    := test

CPPFLAGS += -I. -I$(INCLUDE_DIR) -I$(SRC_DIR) -I$(NET_DIR) \
            -I$(DS_DIR) -I$(INFRA_DIR) -I$(NTYCO_DIR)

# ── 网络层：只有 ntyco ────────────────────────────────────────
NET_SRC   := $(NET_DIR)/coroutinue.c
NTYCO_SRC := $(NTYCO_DIR)/nty_coroutine.c $(NTYCO_DIR)/nty_schedule.c \
             $(NTYCO_DIR)/nty_epoll.c     $(NTYCO_DIR)/nty_socket.c
NET_LIBS  := -lpthread -ldl

# ── 存储引擎四选一（编译期选，靠 -DSTORE_ENGINE 分发）──────────
STORE ?= SKIPLIST_S
STORE_VALID := ARRAY_S RBTREE_S HASH_S SKIPLIST_S

ifeq ($(filter $(STORE),$(STORE_VALID)),)
  $(error STORE 只能是 $(STORE_VALID)，当前是 "$(STORE)")
endif

# ── 内存分配器三选一（编译期选）─────────────────────────────
#   pool     : 自研 size-class 内存池（默认）
#   stdlib   : 直接用 glibc 的 malloc/free
#   jemalloc : 同上，但链接 jemalloc 接管 malloc/free
ALLOC ?= pool
ALLOC_VALID := pool stdlib jemalloc

ifeq ($(filter $(ALLOC),$(ALLOC_VALID)),)
  $(error ALLOC 只能是 $(ALLOC_VALID)，当前是 "$(ALLOC)")
endif

ifneq ($(filter $(ALLOC),stdlib jemalloc),)
  CPPFLAGS += -DKV_ALLOC_STDLIB
endif

ifeq ($(ALLOC),jemalloc)
  LDLIBS += -ljemalloc
endif

# ── 源码分组：按"换个项目还能不能用"分，不按功能分 ──────────────
DS_SRC    := $(DS_DIR)/array.c   $(DS_DIR)/RBTREE.c \
             $(DS_DIR)/hashmap.c $(DS_DIR)/skiplist.c
INFRA_SRC := $(INFRA_DIR)/kvmemctl.c
APP_SRC   := $(SRC_DIR)/kvbuf.c   $(SRC_DIR)/kv_persist.c \
             $(SRC_DIR)/kv_repl.c $(SRC_DIR)/kvlog.c \
             $(SRC_DIR)/kv_conf.c

COMMON_SRC := $(SRC_DIR)/flash_kvstore.c $(APP_SRC) $(NET_SRC) $(NTYCO_SRC) \
              $(DS_SRC) $(INFRA_SRC)

HDRS := $(wildcard $(INCLUDE_DIR)/*.h $(SRC_DIR)/*.h $(NET_DIR)/*.h \
                   $(DS_DIR)/*.h $(INFRA_DIR)/*.h $(NTYCO_DIR)/*.h)

# NET_ENGINE 暂时留着：kv_repl.c / flash_kvstore.c / slave_main.c 里
# 还有 #if NET_ENGINE == NTYCO 的分支。
CPPFLAGS += -DNET_ENGINE=NTYCO -DSTORE_ENGINE=$(STORE)

TARGET       := flash_kv
SLAVE_TARGET := flash_kv_slave

# -luring：持久化落盘（io_uring）的硬依赖，没装 liburing-dev 会链接失败
LDLIBS += $(NET_LIBS) -luring

# ── 测试 ──────────────────────────────────────────────────────
TEST_SRCS := $(wildcard $(TEST_DIR)/testcase*.c)
TEST_BINS := $(TEST_SRCS:.c=)

# 每个 testcase 都要链接的测试支持代码
TEST_SUPPORT_SRC := $(TEST_DIR)/test_action.c \
                    $(TEST_DIR)/test_conn_recv.c \
                    $(TEST_DIR)/test_data.c \
                    $(SRC_DIR)/kv_conf.c

TEST_SUPPORT_HDR := $(TEST_DIR)/test_action.h \
                    $(TEST_DIR)/test_conn_recv.h \
                    $(TEST_DIR)/test_data.h \
                    $(INCLUDE_DIR)/kv_conf.h

TEST_DEPS := $(TEST_SUPPORT_SRC) $(TEST_SUPPORT_HDR)

# ── 默认目标：两个二进制 + 全部 testcase ─────────────────────
all: $(TARGET) $(SLAVE_TARGET) $(TEST_BINS)

# ── 主节点 ────────────────────────────────────────────────────
$(TARGET): $(COMMON_SRC) $(HDRS)
	@echo "== 构建主节点   存储层=$(STORE)  分配器=$(ALLOC) =="
	$(CC) $(CFLAGS) $(CPPFLAGS) $(COMMON_SRC) -o $@ $(LDLIBS)
	@echo "== 完成 $@ =="

# ── 从节点：同一份代码 + -DKV_SLAVE_BUILD ─────────────────────
$(SLAVE_TARGET): $(SLAVE_DIR)/slave_main.c $(COMMON_SRC) $(HDRS)
	@echo "== 构建从节点   存储层=$(STORE)  分配器=$(ALLOC) =="
	$(CC) $(CFLAGS) $(CPPFLAGS) -DKV_SLAVE_BUILD \
	      $(SLAVE_DIR)/slave_main.c $(COMMON_SRC) -o $@ $(LDLIBS)
	@echo "== 完成 $@ =="

# ── testcase：每个 .c 单独编一个，链接测试支持代码 + kv_conf.c ──
test: $(TEST_BINS)

$(TEST_DIR)/%: $(TEST_DIR)/%.c $(TEST_DEPS)
	@echo "== 构建测试 $@ =="
	$(CC) $(CFLAGS) $(CPPFLAGS) $< $(TEST_SUPPORT_SRC) \
	      -o $@ $(LDLIBS)
	@echo "== 完成 $@ =="

clean:
	rm -f $(TARGET) $(SLAVE_TARGET) $(TEST_BINS)
	rm -rf build

.PHONY: all test clean