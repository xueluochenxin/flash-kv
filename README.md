# kvstore

纯 C 实现的 TCP Key-Value 存储服务器。单线程协程 + 可插拔存储引擎 +
io_uring 落盘 + mmap 加载 + 主从同步。



## 技术栈

| 项 | 选型 |
|---|---|
| 语言 | C11（`-std=gnu11`） |
| 网络层 | ntyco 协程（socket hook + epoll 调度） |
| 存储引擎 | array / RBTREE / hashmap / skiplist（编译期四选一） |
| 内存分配 | 自研 size-class 内存池（8B ~ 4KB 细分档位）；可切换 glibc / jemalloc |
| 持久化落盘 | io_uring（AOF 追加 + 快照写盘 + fsync） |
| 持久化加载 | mmap（`MAP_PRIVATE`，失败回退 `read`） |
| 配置 | JSON（自带最小解析器，零第三方依赖） |
| 主从 | 全量推送 + 增量广播 |

---


## 编译

### 依赖

| 依赖 | 用途 | 安装 |
|---|---|---|
| gcc ≥ 9 | `-std=gnu11`、`_Static_assert` | `build-essential` |
| GNU make | 构建 | `build-essential` |
| liburing-dev | 落盘走 io_uring（**硬依赖**，缺了链接失败） | `liburing-dev` |
| libjemalloc-dev | 仅 `ALLOC=jemalloc` 需要 | `libjemalloc-dev` |
| pthread / dl | ntyco | glibc 自带 |

```bash
sudo apt install build-essential liburing-dev
# 想测 jemalloc 再装：
# sudo apt install libjemalloc-dev
```

### 构建

```bash
make                      默认 SKIPLIST_S + 内存池，一次产出 6 个二进制
make STORE=HASH_S         换存储引擎（ARRAY_S / RBTREE_S / HASH_S / SKIPLIST_S）
make ALLOC=stdlib         换内存分配器（pool / stdlib / jemalloc）
make flash_kv             只编主节点（快速迭代）
make test                 只编 test/ 下的 testcase
make clean                删全部产物
```

产物：

| 产物 | 说明 |
|---|---|
| `flash_kv` | 主节点 |
| `flash_kv_slave` | 从节点 |
| `test/testcase1` ~ `test/testcase4` | 测试用例（随 `make` 一起编译） |

>  **换 `STORE` 或 `ALLOC` 之前必须先 `make clean`**。make 只看文件时间戳，
> 不知道你改了变量；源码没动它会认为"已是最新"，你拿到的还是旧配置的二进制。

### 内存分配器（编译期三选一）

| `ALLOC=` | 实际用的 | 说明 |
|---|---|---|
| `pool`（默认） | 自研 size-class 内存池 | 按"可用大小"分档，8B ~ 4KB |
| `stdlib` | glibc 的 `malloc`/`free` | 对照组 |
| `jemalloc` | jemalloc | 链接期接管 `malloc`，需要 `libjemalloc-dev` |

```bash
make clean && make -s ALLOC=pool
make clean && make -s ALLOC=stdlib
make clean && make -s ALLOC=jemalloc && ldd flash_kv | grep jemalloc
```

> 三者的功能完全一致，**只有 `kv_malloc`/`kv_free` 的实现不同** ——



---

## 配置

启动时读取 `config.json`：先找当前目录，找不到依次试 `../config.json`、`../../config.json`。
配置文件缺失时使用内置默认值（`127.0.0.1:8888`、`info`、`incremental`）。

### 完整字段

```json
{
    "master": {
        "listen_ip":   "0.0.0.0",
        "listen_port": 8888,
        "address":     "192.168.74.128"
    },
    "slave": {
        "listen_ip":   "0.0.0.0",
        "listen_port": 8889,
        "address":     "192.168.74.22"
    },
    "log": {
        "level": "info"
    },
    "persist": {
        "mode": "snapshot"
    }
}
```

| 段 | 键 | 类型 | 含义 |
|---|---|---|---|
| `master` / `slave` | `listen_ip` | string | 绑定哪块网卡；`0.0.0.0` = 全部网卡 |
| | `listen_port` | int | 监听端口（1~65535） |
| | `address` | string | **本节点对外可达的 IP**（别人连你时用） |
| `log` | `level` | string | 日志级别，见下表 |
| `persist` | `mode` | string | 持久化模式，见下表 |


### `log.level` —— 4 种

| 值 | 会输出什么 | 适用 |
|---|---|---|
| `debug` | 全部 + 每条命令细节 | 开发 / 查 bug |
| `info` | 启动、加载完成、快照落盘等里程碑 | 想看流程时 |
| `warn` | 只有降级/异常（mmap 回退、从节点重连） | **演示推荐** |
| `error` | 只有致命错误（文件打不开、写盘失败） | 只看错误 |

> `ERROR` 级**永远输出**，不受 `level` 过滤 

### `persist.mode` —— 2 种

| 值 | 启动时读 | 运行时写 | `SAVE` 应答 | 崩溃后能恢复到 |
|---|---|---|---|---|
| `snapshot` | 只读 `data/snapshot.aof` | **不写任何文件**（只向从节点广播） | `+OK`（写快照） | **只有 SAVE 过的数据** |
| `incremental` | 只读 `data/appendonly.aof` | 每条写命令追加 AOF（io_uring） | `-INVALID`（拒绝） | **每一条**（`kill -9` 也安全） |




## 协议

### 请求格式：全参数长度前缀

```
<argc>\r\n
<len1>\r\n<data1>\r\n
<len2>\r\n<data2>\r\n
...
```

**`SET KEY VALUE` 的线上字节：**

```
3\r\n            参数个数 = 3
3\r\nSET\r\n     第 1 个参数：长度 3
3\r\nKEY\r\n     第 2 个参数：长度 3
5\r\nVALUE\r\n   第 3 个参数：长度 5
```

**边界由长度决定，不由分隔符决定** —— 所以 key/value 里可以有空格、`\r`、`\n`、引号、UTF-8。
`len` 是**字节数**，不是字符数（一个汉字 3 字节）。

### 命令

| 命令 | 参数 | 成功 | 失败 |
|---|---|---|---|
| `SET` | key value | `+OK` | `-WRONG` |
| `GET` | key | `$<len>\r\n<value>\r\n` | `$-1`（不存在） |
| `DEL` | key | `+OK` | `-INEXIST` |
| `MOD` | key value | `+OK` | `-INEXIST`（不新建） |
| `EXIST` | key | `:1` | `:0` |
| `SAVE` | — | `+OK` | `-INVALID`（增量模式）/ `-WRONG` |
| `SYNC` | — | （无应答） | — |

`SET` 的语义是 **upsert**：key 已存在则覆盖 value。

`SYNC` 不返回任何字节：主节点把该连接登记为从节点，随后全量数据直接推过去，
这条连接从此改由推送驱动，不再处理客户端命令。

### 应答的 5 种前缀

| 前缀 | 含义 | 示例 |
|---|---|---|
| `+` | 状态 | `+OK\r\n` |
| `-` | 错误 | `-INVALID\r\n` |
| `$` | 数据（长度 + 原始字节） | `$5\r\nVALUE\r\n` |
| `$-1` | 空值（不存在） | `$-1\r\n` |
| `:` | 数字 / 布尔 | `:1\r\n` |

**用 `$` 而不是文本，是为了让"值"和"状态"永不撞车** —— 一个值恰好等于 `INEXIST`
或 `+OK` 时也不会被误判。

### 限制

| 项 | 限制 |
|---|---|
| key / value | **不能为空**（空 key 或空 value 返回 `-INVALID`） |
| 二进制内容 | **不支持 `\0`**（存储层是 `char *` + `strlen`） |
| 单个参数长度 | ≤ 4 MB |
| 单帧总长 | ≤ 8 MB |
| `argc` | 1 ~ 16 |
| 帧语法错误 | **断开连接**（帧错位后无法恢复下一条命令的边界） |
| 命令语义错误 | 只回 `-INVALID`，**连接保持** |

---

## 测试方案

### 四个测试程序（随 `make` 一起编译，无命令行参数）

| 程序 | 连谁 | 干什么 |
|---|---|---|
| `test/testcase1` | 主节点 | 插入 `i = 0..99999`（10w）+ 哨兵1 + **SAVE** |
| `test/testcase2` | 主节点 | 读 `i = 0..99999` 逐条比对 |
| `test/testcase3` | 主节点 | 插入 `i = 100000..149999`（5w）+ 哨兵2 |
| `test/testcase4` | 从节点 | 等两个哨兵 → 读 `i = 0..149999`（15w）逐条比对 |


### 插入的数据构成

10w 条里前 12 条是**手工指定的特殊用例**，其余是规整数据：

| `i` | key | value | 覆盖的场景 |
|---|---|---|---|
| 0 | `article_a` | 约 4.2KB 文章（中英混排 + 空行） | 大 value + CRLF |
| 1 | `article_b` | 约 32.8KB 文章 | 更大的 value |
| 2 | `my key` | `v2` | **key 含空格** |
| 3 | `k3` | `hello world` | value 含空格 |
| 4 | `k4` | `line1\r\nline2` | value 含 CRLF |
| 5 | `k5` | `line1\nline2` | value 含裸 LF |
| 6 | `cn_key` | `中文值` | UTF-8 多字节 |
| 7 | `k7` | `quote"and'apos` | 引号 |
| 8 | `k8` | `  padded  ` | 首尾空格保真 |
| 9 | `  spaced key  ` | `v9` | **key 首尾空格** |
| 10 | `k10` | `INEXIST` | 值撞"不存在"标记 |
| 11 | `k11` | `+OK` | 值撞状态串 |
| 12 ~ 99999 | `k%05d` | `v%05d` | 规模 / 性能 |
| 哨兵 | `zzz_sentinel` / `zzz_sentinel2` | `done` | 主从同步进度标记 |


### 内存测量脚本

`scripts/` 下两个脚本，用于测量三种分配器下的内存占用。

| 脚本 | 作用 |
|---|---|
| `scripts/mem_stat.sh` | 读 `/proc/<pid>/status`，打印一次内存快照 |
| `scripts/mem_bench.sh` | 依次编译并测量 pool / stdlib / jemalloc，汇总成表格 |

```bash
chmod +x scripts/*.sh
./scripts/mem_bench.sh
```

它做四件事：

1. 用 `make ALLOC=pool|stdlib|jemalloc` 编出三个二进制，放进 `build/`
2. 每个态：清 `data/` → 起服务 → 采「开始」
3. 跑 `test/testcase1` 插入 10w 条（**施压**）
4. 再采「结束」，同时读出内核记录的峰值

输出形如：

```
───── ALLOC=pool ─────
开始    VSS=   15464 kB RSS=    1876 kB | 峰值 VSS=   15464 kB  RSS峰值=    1876 kB
结束    VSS=   26156 kB RSS=   12628 kB | 峰值 VSS=   27320 kB  RSS峰值=   13564 kB
```

三个采集点的含义：

| 采集点 | 时刻 | 服务器状态 |
|---|---|---|
| **开始** | 启动后 1 秒，`testcase1` 还没跑 | 空库 |
| **结束** | `testcase1` 退出后 0.5 秒 | 10w 条数据都在内存里 |
| **峰值** | 不需要单独采 —— 就是「结束」那次读到的 `VmPeak`/`VmHWM` | 整个生命周期的最大值 |

> 「峰值」不是采样出来的，是内核在 `VmPeak`（VSS 最大值）和 `VmHWM`（RSS 最大值）
> 里自动记录的历史水位，读一次即可。
>
> 被测量的是 `flash_kv` 进程；`testcase1` 只是往它灌数据的另一个进程，自身内存与结论无关。


---

## 性能数据

### 内存三态（10w 条数据）

> 测量条件：`-O0` 构建、单机、单次运行；数据来自 `/proc/<pid>/status`。
> jemalloc 设置了 `MALLOC_CONF=narenas:1` 限制 arena 数量。

| 分配器 | RSS 开始 | RSS 峰值 | RSS 结束 | 每条数据 |
|---|---|---|---|---|
| glibc（`ALLOC=stdlib`） | 1884 kB | 17160 kB | 16508 kB | ≈ 150 B |
| **内存池（`ALLOC=pool`）** | 1876 kB | 13564 kB | **12628 kB** | **≈ 110 B** |
| jemalloc（`ALLOC=jemalloc`） | 4792 kB | 12932 kB | 12932 kB | ≈ 83 B |

| 分配器 | VSS 开始 | VSS 峰值 | VSS 结束 |
|---|---|---|---|
| glibc | 15464 kB | 31156 kB | 29992 kB |
| 内存池 | 15464 kB | 27320 kB | 26156 kB |
| jemalloc | 36192 kB | 45408 kB | 45408 kB |


