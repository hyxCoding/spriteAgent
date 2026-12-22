# 数据库

会话与模型上下文的持久化。SQLite 3.53.4，单文件，无服务端，不联网。

## 存什么

| 表 | 内容 | 粒度 |
| --- | --- | --- |
| `sessions` | 会话本身 | 一个会话一行 |
| `turns` | 问答记录 | 一轮一行（Q + A） |
| `session_context` | 模型上下文及其 token 用量 | 整体一份 |

`turns` 和 `session_context` 不是同一份数据的两种表示，所以不构成"两份真相"：一轮在 `turns` 里是 1 行，在上下文里是几十条（含工具调用与工具结果），粒度差一个数量级。

**不存**：系统提示词（随代码演进，存进库会和代码里的版本打架）、思考过程（只是流式回调，不在上下文里）、工具结果的独立记录（只作为上下文的一部分存在于 blob 里）。

## 表结构

### sessions

`id` 用 `AUTOINCREMENT`：这个 id 会对外出现，删掉之后被复用会让人困惑。

`title` 是短标签，默认截取自首轮问题、能改。

`workspace` 是会话绑定的工作目录，每次 `commit_turn` 跟着刷新，恢复会话时读回最后那个。
存绝对路径（正斜杠 UTF-8），空串表示没设过。
目录可能已经被删掉或挪走，所以恢复失败只警告，不挡会话恢复。

### turns

Q 和 A 在同一行，因为"一轮结束写一次"本身就是原子的，一行 INSERT 最简单。

`id` 用普通 rowid 而不是 `AUTOINCREMENT`：它从不离开数据库，只用来排序，复用无害，还能省掉 `sqlite_sequence` 的写入。

`answer` 允许空串（模型返回空文本且无工具调用时如实记录），不用 `NULL` —— 语义是"这一轮的回答是空的"，不是"没有回答"。

### session_context

与 `sessions` 严格 1:1，`session_id` 既是主键又是外键。

**为什么是整体 blob 而不是逐条消息行**：压缩是**整体重写**上下文（把一段历史换成一条摘要）。拆成逐条行就必须回答"哪些行被摘要替换了、被保留的尾部怎么去重"，那是用 O(n²) 的复杂度换 O(1) 的查询。一行 blob 让"上下文是一个可变状态"这个事实直接落在 schema 上，压缩逻辑因此对存储层完全透明。

`messages_json` 用 `TEXT` 而不是 `BLOB`：UTF-8 下体积一样，但 `sqlite3` CLI 能直接看，也能用 JSON1 函数查。

`usage` 记上次请求的 tokens，和上下文存在同一行：它描述的就是这份上下文有多大，分开存会出现"上下文换了、用量还是旧的"。恢复会话时连它一起读回，下一次判断该不该压缩就有依据，不用等第一轮请求回来才知道。

## DDL

```sql
-- 建库前设置，只影响新建的库文件
PRAGMA page_size = 4096;

-- 持久化到文件头，设一次即可
PRAGMA journal_mode = WAL;

CREATE TABLE IF NOT EXISTS sessions (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,   -- 对外可见的稳定 id
    title      TEXT    NOT NULL DEFAULT '',         -- 短标签
    workspace  TEXT    NOT NULL DEFAULT '',         -- 会话绑定的工作目录
    created_at INTEGER NOT NULL,                    -- unix 秒，UTC
    updated_at INTEGER NOT NULL
) STRICT;

CREATE TABLE IF NOT EXISTS turns (
    id         INTEGER PRIMARY KEY,                 -- 只在库内排序，不对外
    session_id INTEGER NOT NULL REFERENCES sessions(id) ON DELETE CASCADE,
    question   TEXT    NOT NULL,
    answer     TEXT    NOT NULL,
    created_at INTEGER NOT NULL
) STRICT;

CREATE INDEX IF NOT EXISTS idx_turns_session ON turns(session_id, id);

CREATE TABLE IF NOT EXISTS session_context (
    session_id    INTEGER PRIMARY KEY REFERENCES sessions(id) ON DELETE CASCADE,
    messages_json TEXT    NOT NULL,
    usage         INTEGER NOT NULL DEFAULT 0,       -- 上次请求的 tokens
    updated_at    INTEGER NOT NULL
) STRICT;
```

`STRICT` 表：类型写错时直接报错，而不是被 SQLite 的动态类型静默接受（`"abc"` 塞进 INTEGER 列也能存）。和项目里"取值一律走严格接口"的调子一致。

只建了一个索引。`sessions` 按 `updated_at` 排序取列表，但会话数量是几百的量级，全表扫描加排序的开销可以忽略，不值得为它维护一个索引。`idx_turns_session` 服务"取某会话的全部轮次"（`WHERE session_id = ? ORDER BY id`）。

## PRAGMA 分两类

这里最容易搞错：有些是**文件属性**（设一次就写进文件头），有些是**连接属性**（每次开库都要重设）。

| PRAGMA | 值 | 生效范围 | 理由 |
| --- | --- | --- | --- |
| `page_size` | 4096 | 文件，建库前 | 大 blob 走 overflow page |
| `journal_mode` | WAL | 文件，设一次 | 读写不互斥，崩溃安全 |
| `synchronous` | NORMAL | **连接** | WAL 下 commit 不 fsync，丢最后一轮可以接受 |
| `foreign_keys` | ON | **连接** | SQLite 默认关闭，`CASCADE` 会静默失效 |
| `busy_timeout` | 5000 | **连接** | 两个进程同时开库时不要立刻 `SQLITE_BUSY` |
| `wal_autocheckpoint` | 4000 页 | **连接** | 默认 1000 页 ≈ 4MB，大上下文几乎每轮触发一次 checkpoint；调到 16MB 把 checkpoint 摊到几轮一次 |

`foreign_keys` 默认关闭是 SQLite 的历史包袱，忘了开就等于所有 `ON DELETE CASCADE` 都是装饰。

## 七条不变量

1. `turns` 只增不改不删（删会话除外）。
2. 每个 `sessions` 行**至少有一条** `turns` —— 不允许空壳会话。
3. 有 `turns` 必有 `session_context`，严格 1:1。
4. `session_context.updated_at == sessions.updated_at`。
5. 同一会话内 `turns.id` 严格递增，即对话顺序。
6. 所有时间戳是 UTC 秒。
7. `sessions.updated_at` 只在提交一轮时更新，改 `title` 不动它（否则改个名字就把会话顶到列表最前面）。

2/3/4 是跨表约束，SQLite 没法用 `CHECK` 表达，靠"只有一条写入路径、三张表在同一个事务里改"来保证。这是整个设计的核心保证，不是可有可无的约定。

## 写入语义

一轮一个事务：

```
BEGIN IMMEDIATE;
  INSERT INTO sessions ...                              -- 仅第一轮
  INSERT INTO turns(session_id, question, answer, created_at) VALUES (...);
  INSERT INTO session_context(session_id, messages_json, usage, updated_at) VALUES (...)
    ON CONFLICT(session_id) DO UPDATE SET
      messages_json = excluded.messages_json,
      usage         = excluded.usage,
      updated_at    = excluded.updated_at;
  UPDATE sessions SET updated_at = ? WHERE id = ?;
COMMIT;
```

失败不开事务，库里一个字节都不变。所以库里不存在"半轮数据"，也不存在"有 QA 但没有对应上下文"这种状态。

`BEGIN IMMEDIATE` 一开始就拿写锁，避免后面升级锁时撞上 `BUSY`。

## 容量

**不预留空间。** SQLite 按需分配页：`TEXT` 没有长度声明（`VARCHAR(N)` 的 `N` 会被忽略），schema 里不存在"给这一行留 4MB"这种概念。实际写入 4MB 才占约 1024 个 overflow page，平时 200KB 就只占 200KB。

| 项 | 量级 |
| --- | --- |
| 1 条 turn | 1~4 KB（QA 文本） |
| 1 份 context | 常态 100~500 KB，最大 4 MB 量级 |
| 1 个会话 | 4 MB 量级 |
| 100 个会话 | ~400 MB |

库不截断、不校验，存多少写多少。

代价在写入放大量：一份 4MB 的上下文每次覆盖写，WAL 写 4MB，checkpoint 再把 4MB 搬回主库文件，单轮约 8MB I/O。SSD 上是十几毫秒，相对一轮模型请求（秒级）可以忽略，但 `wal_autocheckpoint` 要相应调大，否则每轮都触发一次 checkpoint。

文件只涨不缩：上下文从 4MB 降回 200KB 后，腾出的页进 freelist 被后续数据复用，但文件本身不会变小。需要缩文件时手动 `VACUUM`——它会重写整个文件、需要约 2 倍临时空间，别在对话中途做。WAL 文件 checkpoint 后同样不会自动缩小。

## 表结构没有版本机制

每次 `open` 都跑一遍 `CREATE TABLE IF NOT EXISTS`，重复打开同一个库无害。

代价要说清楚：改了表结构之后，老库不会被识别出来——`IF NOT EXISTS` 会认为表已经存在直接跳过，然后第一次查新列时报 `no such column`。现在只有一个版本，删库重建就够了；真需要兼容老库时再引入 `PRAGMA user_version` 和迁移分支，那时再加。

## 删除

删会话 = `DELETE FROM sessions WHERE id = ?`，`CASCADE` 带走 `turns` 和 `session_context`（依赖 `foreign_keys=ON`）。

## 明确不设计的

| 不做 | 原因 |
| --- | --- |
| 逐条上下文消息行 | 压缩是整体重写，拆行要维护替换关系 |
| 每轮上下文快照 | 存储 O(n²)，且没有回滚到第 N 轮的需求 |
| `model` 列 | 可后加，`ALTER TABLE ADD COLUMN` 成本为零，不必现在设计 |
| 压缩元数据（被覆盖的 seq 区间、保留的消息） | 上下文整体落盘后，这些指针没有存在的必要 |

## 另一份库：工作目录索引

`<cwd>/.spriteAgent/index.db` 是独立的第二个库，和会话库没有任何引用关系：
换工作目录就换一份索引，会话历史不受影响。

```sql
CREATE TABLE IF NOT EXISTS files (
    id          TEXT PRIMARY KEY,          -- <文件名主干>_<fnv1a32(rel_path) 8 位 hex>
    rel_path    TEXT NOT NULL UNIQUE,      -- 正斜杠，相对工作目录
    width       INTEGER NOT NULL,
    height      INTEGER NOT NULL,
    description TEXT NOT NULL DEFAULT ''
) STRICT;

CREATE TABLE IF NOT EXISTS frame_sets (
    id          TEXT PRIMARY KEY,          -- set_<源图 id>
    rel_dir     TEXT NOT NULL UNIQUE,      -- 正斜杠，相对工作目录
    source_id   TEXT NOT NULL DEFAULT '',  -- 源图 id
    canvas_w    INTEGER NOT NULL,
    canvas_h    INTEGER NOT NULL,
    frame_count INTEGER NOT NULL,
    rows        INTEGER NOT NULL DEFAULT 0,
    cols        INTEGER NOT NULL DEFAULT 0,
    description TEXT NOT NULL DEFAULT ''
) STRICT;

CREATE TABLE IF NOT EXISTS frame_offsets (
    set_id   TEXT NOT NULL,
    idx      INTEGER NOT NULL,             -- 1..frame_count
    offset_x INTEGER NOT NULL,
    offset_y INTEGER NOT NULL,
    PRIMARY KEY (set_id, idx)
) STRICT;
```

PRAGMA 和会话库同一套：`journal_mode=WAL`、`synchronous=NORMAL`、`busy_timeout=5000`。
不设 `page_size`（行只有几十字节，用不上 4KB 页），也不设 `wal_autocheckpoint`
（索引的写入量比上下文小几个数量级）。

`files` 存普通图片。`rel_path` 上的 UNIQUE 是去重的唯一手段：同一路径重复扫描不会新增行。
`id` 按相对路径哈希，原地改图不会变；`id` 查询区分大小写，正好走主键索引。
扫描每次都读文件头拿宽高，和库里对不上就 UPDATE —— 原地 resize 之后索引里的尺寸跟着变。
增删改包在一个事务里 —— 不开事务逐条 INSERT，几千个文件就是几千次 fsync。
磁盘上没了的记录直接 `DELETE`，不留软删除标记；描述跟着记录一起没
（扫描超上限或遍历中断时跳过删除，避免误删没扫到的记录）。
扫描递归子目录,跳过 `.` 开头的目录和文件;只收后缀是 `.png` 且 PNG 文件头合法的文件。
所以 `.spriteAgent` 里的帧文件不会进 `files`。

`frame_sets` 存帧集，一个源图最多对应一个帧集：`id = set_<源图 id>`，`rel_dir` 固定为
`.spriteAgent/frame_sets_/<源图 id>`；`frame_offsets` 按 `idx` 存每帧在画布上的偏移。
同一源图重新拆帧时按 `rel_dir` 覆盖更新，保留原有描述。
`load_frame_set` 每次使用前校验帧目录存在、`01.png…NN.png` 齐全且没有超出帧数的编号帧、
文件可读、偏移不超出画布；校验失败会删除该帧集记录，并在错误里指出 `source_id`。
`list` / `find_many` / `set_descriptions` 同时覆盖普通图片和帧集；`locate` 只查普通图片。
`update_frame_set_offsets` 在一个事务里更新画布尺寸并整体替换偏移。

### 新文件落在哪

路径规则写死在 `FileIndex` 里，工具层不拼路径：

| 谁产出的 | 落点 |
| --- | --- |
| `generate_image` / `image_stitch` | `<cwd>/generated_images_/<name>.png` |
| `image_split_frames` | `<cwd>/.spriteAgent/frame_sets_/<源图 id>/01.png … 99.png` |

普通图片分三步：

1. `register_image(name)` —— 先插一行，宽高记 0，返回 `{id, path}`。文件这时还不存在。
2. 工具按返回的 path 写盘。
3. `update_size(id)` —— 读文件头把宽高补进那一行。

先登记后写盘，是为了让新 ID 在同一轮里就能用（拆帧 → 拼回这条流程靠它）。
写盘失败时库里会留一行宽高为 0 的记录，下一轮扫描发现文件不在，直接删掉。

帧集分三步：

1. `prepare_frame_set(source_id, count)` —— 只算目录和 `01.png…NN.png` 的绝对路径，不写库、不写文件。
2. 工具按返回的落点写帧文件。
3. `register_frame_set(...)` —— 写 `frame_sets` 行并整体替换 `frame_offsets`，返回帧集 id。

