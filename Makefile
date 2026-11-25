#    make                   默认 ntyco + skiplist，产出两个二进制
#    make NET=reactor       换网络层（从节点只支持 ntyco）
#    make STORE=HASH_S      换存储引擎（将来改成运行期可选，此项仅作默认值）
#    make test              编译 test/ 下所有 test_*.c
#    make clean             删全部产物
CC ?=gcc
CFLAGS ?= -std=gnu11 -g -O0 -Wall -Wextra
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


NET ?= ntyco

ifeq ($(NET),ntyco)
  NET_SRC    := $(NET_DIR)/coroutinue.c
  NTYCO_SRC  := $(NTYCO_DIR)/nty_coroutine.c $(NTYCO_DIR)/nty_schedule.c \
                $(NTYCO_DIR)/nty_epoll.c     $(NTYCO_DIR)/nty_socket.c
  NET_LIBS   := -lpthread -ldl
  NET_ENGINE := NTYCO
else ifeq ($(NET),reactor)
  NET_SRC    := $(NET_DIR)/reactor.c
  NTYCO_SRC  :=
  NET_LIBS   := -lpthread -ldl
  NET_ENGINE := REACTOR
else ifeq ($(NET),proactor)
  NET_SRC    := $(NET_DIR)/proactor.c
  NTYCO_SRC  :=
  NET_LIBS   := -lpthread -ldl -luring
  NET_ENGINE := PROACTOR
else
  $(error NET 只能是 ntyco / reactor / proactor，当前是 "$(NET)")
endif

STORE ?= SKIPLIST_S
STORE_VALID := ARRAY_S RBTREE_S HASH_S SKIPLIST_S

ifeq ($(filter $(STORE),$(STORE_VALID)),)
  $(error STORE 只能是 $(STORE_VALID)，当前是 "$(STORE)")
endif

# ── 源码分组：按"换个项目还能不能用"分，不按功能分 ──────────────
DS_SRC    := $(DS_DIR)/array.c $(DS_DIR)/RBTREE.c \
             $(DS_DIR)/hashmap.c $(DS_DIR)/skiplist.c
INFRA_SRC := $(INFRA_DIR)/kvmemctl.c
APP_SRC   := $(SRC_DIR)/kvbuf.c $(SRC_DIR)/kv_persist.c $(SRC_DIR)/kv_repl.c\
             $(SRC_DIR)/kvlog.c $(SRC_DIR)/kv_conf.c

COMMON_SRC := $(SRC_DIR)/flash_kvstore.c $(APP_SRC) $(NET_SRC) $(NTYCO_SRC) \
              $(DS_SRC) $(INFRA_SRC)


HDRS := $(wildcard $(INCLUDE_DIR)/*.h $(SRC_DIR)/*.h $(NET_DIR)/*.h \
                   $(DS_DIR)/*.h $(INFRA_DIR)/*.h $(NTYCO_DIR)/*.h)

CPPFLAGS += -DNET_ENGINE=$(NET_ENGINE) -DSTORE_ENGINE=$(STORE)

TARGET       := flash_kv
SLAVE_TARGET := flash_kv_slave
LDLIBS       += $(NET_LIBS)
all: $(TARGET) $(SLAVE_TARGET)
$(TARGET): $(COMMON_SRC) $(HDRS)
	@echo "== 构建主节点   网络层=$(NET)  存储层=$(STORE) =="
	$(CC) $(CFLAGS) $(CPPFLAGS) $(COMMON_SRC) -o $@ $(LDLIBS)
	@echo "== 完成 $@ =="

# ── 从节点：同一份代码 + -DKV_SLAVE_BUILD，产物落在 secondary_node/ ──
$(SLAVE_TARGET): $(SLAVE_DIR)/slave_main.c $(COMMON_SRC) $(HDRS)
	@mkdir -p $(SLAVE_DIR)
	@echo "== 构建从节点   网络层=$(NET)  存储层=$(STORE) =="
	$(CC) $(CFLAGS) $(CPPFLAGS) -DKV_SLAVE_BUILD \
	      $(SLAVE_DIR)/slave_main.c $(COMMON_SRC) -o $@ $(LDLIBS)
	@echo "== 完成 $@ =="
TEST_SRCS := $(wildcard $(TEST_DIR)/test_*.c)
TEST_BINS := $(TEST_SRCS:.c=)

test: $(TEST_BINS)

$(TEST_DIR)/%: $(TEST_DIR)/%.c
	@echo "== 构建测试 $@ =="
	$(CC) $(CFLAGS) $(CPPFLAGS) $< -o $@ $(LDLIBS)

clean:
	rm -f $(TARGET) $(SLAVE_TARGET) $(TEST_BINS)

.PHONY: all test clean





