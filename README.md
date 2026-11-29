# LSM-Tree KV 存储引擎

一个从零实现的单机键值存储引擎，参考 LevelDB 的整体设计（WAL + MemTable + SSTable + MANIFEST），
用 C++17 编写，约 1900 行。目标不是做一个能上线的数据库，而是把 **"顺序写 + 分层存储 + 崩溃一致性"**
这条链路完整走通，并把每个设计决策的代价讲清楚。

## 1. 功能与边界

| 已实现 | 说明 |
| --- | --- |
| `Put` / `Get` / `Delete` | 删除通过墓碑（tombstone）实现，不物理删除 |
| 多版本 | 记录带全局递增 `seq`，同 key 按 `seq` 降序存放 |
| WAL | 追加写 + 每条记录 CRC32 + 可配置 `fdatasync` + 崩溃尾部截断 |
| MemTable | 跳表（SkipList），按 `(key asc, seq desc)` 有序，支持快照可见性查询 |
| SSTable | 有序记录 + 尾部全量索引 + 36 字节 Footer（含 magic 与 CRC） |
| MANIFEST | 原子提交（tmp → fsync → rename → fsync dir），记录有效 SST 集合与 WAL 水位 |
| 崩溃恢复 | 孤儿文件清理、过期 WAL 删除、WAL 重放、seq 恢复、WAL 重建 |
| 并发 | 8 线程并发写已测（全局锁串行化） |

**明确没有做**：Compaction、Bloom Filter、Block Cache、迭代器/范围扫描、
WriteBatch、对外快照 API、文件锁、多进程支持。

---

## 2. 架构总览

写路径（所有状态变更都收敛到 MANIFEST 这一个提交点）：

```
   Put/Delete
       |
       v
  +----------------------+       +------------------------+       +---------------------------+
  | WAL                  |  -->  | MemTable (SkipList)    |  -->  | Flush when >= 4MB         |
  | append + crc32       |  -->  | key asc, seq desc      |  -->  | tmp -> fsync -> rename    |
  +----------------------+       +------------------------+       +-------------+-------------+
                                                                                |
                                                                                v
                                                                  +-------------+-------------+
                                                                  | MANIFEST (commit)         |
                                                                  | valid SSTs + log_number   |
                                                                  +---------------------------+
```

读路径（新文件优先，四态返回）：

```
   Get(key)
     -> MemTable               命中 -> Found / Deleted
     -> SSTable（新 -> 旧）     内存索引二分 + 顺序扫同 key 版本
          -> 命中墓碑              => Deleted
          -> 版本全部 > snapshot   => TooNew
          -> 都未命中              => NotFound
```

磁盘上只有三类文件：

```
testdb/
  000001.log        WAL：追加写，编号单调递增
  000002.sst        SSTable：不可变，按 key 有序
  MANIFEST          当前有效 SST 集合 + WAL 水位（唯一权威状态）
  MANIFEST.tmp      原子写中间文件（崩溃后一律删除）
```

---

## 3. 磁盘格式

### 3.1 WAL 记录（同时是 SSTable 的数据记录格式）

| 字段 | 长度 | 说明 |
| --- | --- | --- |
| type | 1 B | `0` = 墓碑（删除），`1` = 正常值 |
| klen | 4 B | key 长度，大端 |
| key | klen B | 原始字节，允许 `\0` |
| vlen | 4 B | value 长度，大端 |
| value | vlen B | 墓碑时为空 |
| seq | 8 B | 全局递增序号，大端 |
| crc32 | 4 B | 覆盖前面所有字节（type…seq） |

约束：`klen <= 64KB`、`vlen <= 64MB`（`WAL.h` / `WAL.cpp` 中校验）。
没有总长度字段，读取只能顺序解析——换来写入路径简单、单次 `write` 即可。

### 3.2 SSTable 布局

```
+----------------+----------------+------------------+
| Data records   | Index block    | Footer (36 B)    |
+----------------+----------------+------------------+
```

| 区域 | 内容 |
| --- | --- |
| Data | 按 `(key asc, seq desc)` 排列的记录，格式同 3.1 |
| Index | 每条记录一项：`[klen 4B][key][offset 8B][crc 4B]` |
| Footer | `[index_offset 8B][index_size 8B][max_seq 8B][magic 8B][crc 4B]` |

尾部放索引的原因：写入时不必预留空间、可以一遍顺序写到尾；读取时 `pread` 最后 36 字节即可定位索引。
magic 防止把其它文件误当 SSTable；Footer CRC 防止 `index_offset` 被损坏后指向垃圾区域。

### 3.3 MANIFEST

```
[magic 8B "MANIFEST"][log_number 8B][count 4B][sst_number 8B x count][crc32 4B]
```

- `log_number`：WAL 水位线，编号 `<= log_number` 的 `.log` 已被某个 SST 完整覆盖，可删、不再重放。
- 写入方式：`MANIFEST.tmp` → `fsync` → `rename` → `fsync(dir)`，保证原子可见。

---

## 4. 三条关键路径

### 4.1 写路径

1. 取全局锁，`flush_failed_` 时直接拒绝写（只读保护）。
2. `seq = last_seq_ + 1`，先 `WAL::Append`（可选 `fdatasync`）。
3. 插入 MemTable，更新 `last_seq_`。
4. 内存占用 `>= write_buffer`（默认 4MB）时同步执行 flush：
   1. 遍历 MemTable 顺序写 `NNNNNN.sst.tmp`；
   2. `fsync` 文件 → `rename` 成 `.sst` → `fsync` 目录；
   3. **写 MANIFEST（提交点）**；
   4. 装载新的 `SSTableReader` 到头插位置（保持"新文件在前"）；
   5. 重置 MemTable，关闭并删除旧 WAL，开一个新编号的 WAL。

### 4.2 读路径

1. 查 MemTable；四态返回。
2. 按"新 → 旧"依次查 SSTable：内存索引二分到第一个 `>= key` 的记录，顺序扫同 key 的多个版本。
3. `seq <= snapshot` 才可见；命中墓碑返回 `Deleted`；全部过新返回 `TooNew`；否则继续查更旧的文件。

`snapshot` 参数目前恒为 `UINT64_MAX`（对外还没有快照 API），但底层语义已经按多版本实现。

### 4.3 恢复路径（`DB::Open`）

1. 读 MANIFEST（不存在则初始化一个空 MANIFEST）。
2. 扫目录：删除所有 `*.tmp`、删除不在 MANIFEST 里的 `.sst`、删除编号 `<= log_number` 的 `.log`。
3. 升序加载有效 SSTable（头插，最终列表降序 = 新文件在前）。
4. 按编号升序重放剩余 WAL；尾部损坏则截断到最后一条完整记录。
5. `last_seq_ = max(MemTable 最大 seq, 所有 SST 的 max_seq)`。
6. 新建一个 WAL，把重放出来的 MemTable 全量回写并 `fsync`（保证二次崩溃不丢）。
7. 提交新 MANIFEST（`log_number = 新 WAL 编号 - 1`），删除更旧的 WAL。

---

## 5. 崩溃一致性设计

所有"多文件状态变更"都收敛到 **MANIFEST 这一个原子提交点**；SSTable 文件本身只是候选，不算数。

| 崩溃时机 | 磁盘状态 | 恢复行为 | 结果 |
| --- | --- | --- | --- |
| 写 `.tmp` 过程中 | 残留 `.tmp` | 一律删除 | 数据仍在旧 WAL，无损 |
| `.sst` 已 rename，MANIFEST 未提交 | 孤儿 `.sst` | 删除孤儿 | 数据仍在旧 WAL，无损 |
| MANIFEST 已提交，旧 WAL 未删 | 新旧 WAL 并存 | 按 `log_number` 删旧 WAL | 不重复重放 |
| 恢复阶段新旧 WAL 并存 | 两份相同记录 | 都重放，同 `(key, seq)` 幂等 | 结果一致 |
| WAL 尾部半条记录 | 最后一个记录不完整 | 校验 type/klen/vlen/CRC，截断 | 前面记录保留 |
| WAL 首条即损坏 | 头部非法 | 拒绝打开并报错 | 避免"静默缺数据" |

---

## 6. 目录结构

```
.
├── DB.h / DB.cpp            # 对外接口 + Open/Recover/Flush（提交点都在这里）
├── memtable.h / .cpp        # MemTable：加锁封装 SkipList，统计内存占用
├── skiplist.h / .cpp        # 跳表：按 (key asc, seq desc)，四态查找
├── WAL.h / WAL.cpp          # 追加写、fdatasync、重放与尾部截断
├── sstable.h / sstable.cpp  # Builder（.tmp→rename、fsync dir）与 Reader（索引常驻 + 二分）
├── manifest.h / .cpp        # 原子写/读 MANIFEST、FsyncDir
├── slice.h                  # 轻量 Slice（不拥有内存）
├── test_io.cpp              # 主测试套件（7 组）
├── test_p0.cc               # 崩溃注入 + 并发测试
├── .github/workflows/build.yml  # CI：编译并运行 test_io / test_p0
├── makefile                 # test_io / test_p0 / test / asan / clean
├── LICENSE                  # MIT
└── README.md
```


## 7. 接口

```cpp
DB::Options opt;
opt.db_path     = "./testdb";
opt.write_buffer = 4 * 1024 * 1024;  // 4MB
opt.sync_wal     = true;             // 每条写都 fdatasync

DB* db = DB::Open(opt);              // 失败返回 nullptr
db->Put("k", "v");                   // true = 成功
std::string v;
db->Get("k", &v);                    // true = 存在且未被删除
db->Delete("k");
delete db;                           // 析构时 Sync WAL
```

语义说明）：

- `Get` 返回 `false` 表示"不存在 **或** 已删除"，当前无法区分；要区分需要引入 `Status`。
- `Put` 在 flush 失败时返回 `false`，但这条记录其实已经写进 WAL——属于"部分成功"，调用方重试是幂等的。
- 所有操作由一把 `std::mutex` 串行化，`Get` 期间也在锁内做磁盘 IO。

---

## 8. 已知限制

1. **没有 Compaction**：文件数随写入线性增长，读放大 O(文件数)，旧版本与墓碑永不回收（空间放大）。
2. **没有 Bloom Filter**：查一个不存在的 key 也要挨个文件二分。
3. **索引是全量的**：每条记录一个索引项，内存 O(记录数)；同 key 的历史版本也各占一项。
4. **点查的 pread 次数偏多**：一条记录分 7 次系统调用读取（type/klen/key/vlen/value/seq/crc）。
5. **单锁 + 同步 flush**：flush 在写锁内执行，写延迟有周期性长尾。
6. **MANIFEST 全量重写**：每次 flush O(文件数) 写一遍并 fsync。
7. **数据 CRC 失败只打日志并当作 NotFound**：应向上返回 Corruption 并进入只读/修复流程。
8. **无 LOCK 文件**：两个进程同时打开同一目录会互相破坏。
9. **无 Iterator/Scan、WriteBatch、对外快照 API**。
10. **错误处理是 bool + 异常混用**，没有统一 `Status`。
---

