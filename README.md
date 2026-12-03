# kvstore

纯 C 实现的 TCP Key-Value 存储服务器。单线程协程 + 可插拔存储引擎 +
io_uring 落盘 + mmap 加载 + 主从同步。

> 二进制名沿用 `flash_kv`（主节点）/ `flash_kv_slave`（从节点）。

## 技术栈

| 项 | 选型 |
|---|---|
| 语言 | C11（`-std=gnu11`） |
| 网络层 | ntyco 协程（socket hook + epoll 调度） |
| 存储引擎 | array / RBTREE / hashmap / skiplist（编译期四选一） |
| 内存分配 | 自研 size-class 内存池（9 档，16B ~ 4KB） |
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
| pthread / dl | ntyco | glibc 自带 |

```bash
sudo apt install build-essential liburing-dev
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

>  **换 `STORE` 之前必须先 `make clean`**。make 只看文件时间戳，
> 不知道你改了变量；源码没动它会认为"已是最新"，你拿到的还是旧引擎的二进制。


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

> `ERROR` 级**永远输出**，不受 `level` 过滤 —— 避免调高级别后把致命错误也吞掉。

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

**三个设计要点：**

1. **value 和序号绑定**（`v%05d` 而不是固定串）—— 否则"张冠李戴"（key A 返回了 key B 的值）测不出来。
2. **fill 和 verify 调同一个 `kv_build_case(i)`** —— 两个独立进程不需要传递期望值，天然一致。
3. **哨兵必须是字典序最大的 key**（`zzz_` 前缀）—— 全量同步按 key 有序遍历推送，
   只有最后被推的那条到了，才能保证前面全部到了。

### 三个演示场景

#### ① 增量持久化（10w 恢复）

```bash
# config.json: "mode": "incremental"
make -s && rm -rf data
./flash_kv &
./testcase1            # 插 10w；SAVE 返回 -INVALID（只 WARN，不算失败）
kill -9 %1
./flash_kv &           # 重启：mmap 加载 appendonly.aof
./testcase2            # 验 10w
```

#### ② 全量持久化（10w 恢复）

```bash
# config.json: "mode": "snapshot"
make -s && rm -rf data
./flash_kv &
./testcase1            # 插 10w + SAVE → +OK，生成 data/snapshot.aof
kill -9 %1
./flash_kv &           # 重启：mmap 加载 snapshot.aof
./testcase2            # 验 10w
```

#### ③ 主从同步（10w 全量 + 5w 增量 = 15w）

```bash
# VM1
./flash_kv &
./testcase1            # 插 10w + 哨兵1
./testcase2            # 验主节点 10w

# VM2
./flash_kv_slave       # 连 VM1 → SYNC → 全量拉取 10w

# VM1
./testcase3            # 再插 5w + 哨兵2（走增量广播）
./testcase4            # 等两个哨兵 → 验从节点 15w
```

`testcase4` 会先等 `zzz_sentinel`（全量 10w 到齐）再等 `zzz_sentinel2`（增量 5w 追上），
两个都到了才开始比对 —— 否则会把"还没同步完"误判成"数据不一致"。


---

## 性能数据

> 数据待补。测量条件：`-O2` 构建、单机、10w 条数据、取 3 次中位数。

| 场景 | 数据量 | 耗时 | 吞吐 | 备注 |
|---|---|---|---|---|
| 插入（SKIPLIST_S） | 10w | — | — | — |
| 插入（HASH_S） | 10w | — | — | — |
| 插入（RBTREE_S） | 10w | — | — | — |
| 插入（ARRAY_S） | 10w | — | — | — |
| 重启加载 + 校验（mmap） | 10w | — | — | 含 `testcase2` 的比对时间 |
| SAVE 全量落盘 | 10w | — | — | io_uring 写 + fsync |
| 主从全量同步 | 10w | — | — | 主节点推送 + 从节点重放 |
| 主从增量广播 | 5w | — | — | 逐条广播 |
| 内存三态 · 无池 | 10w | VSS/RSS | — | 开始 / 峰值 / 结束 |
| 内存三态 · 内存池 | 10w | VSS/RSS | — | 同上 |
| 内存三态 · jemalloc | 10w | VSS/RSS | — | 同上 |

---

## 已知限制

| 限制 | 说明 |
|---|---|
| 不支持 `\0` | 存储层是 `char *` + `strlen`/`strcmp` 链路 |
| key / value 不能为空 | 协议层允许，引擎层拒绝（回 `-INVALID`） |
| `snapshot` 模式靠 SAVE 落盘 | 不发 SAVE 就什么都不写，崩溃即丢 |
| 从节点不落盘 | 纯内存重放，重启需重新全量拉取 |
| 从节点未做只读拦截 | 客户端写从节点会写进本地引擎，下次全量时被覆盖 |
| 断线只能重新全量 | 没有 offset / 环形缓冲，重连即重灌 |
| 主节点靠发送失败发现从节点断开 | 惰性检测，无心跳 |
| 单线程 | 全量 dump / 全量推送期间会阻塞其他请求 |
| io_uring 同步语义 | 每条写"提交即等"，拿不到批量提交的吞吐收益（换取崩溃语义与 `write()` 一致） |
| 主从模块少量 `printf` 未接入日志 | 分级日志尚未覆盖全部路径 |