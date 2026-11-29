# LSM-Tree KV 存储引擎

一个从零实现的单机键值存储引擎，参考 LevelDB 的整体设计（WAL + MemTable + SSTable + MANIFEST），
用 C++17 编写，约 1900 行。目标不是做一个能上线的数据库，而是把 **"顺序写 + 分层存储 + 崩溃一致性"**
这条链路完整走通，并把每个设计决策的代价讲清楚。

- 语言 / 构建：C++17，GNU Make，Linux 下开发与测试（依赖 `pread`、`fdatasync`、`fsync(dir)`、`rename` 语义；macOS 未验证）
- 数据模型：`std::string` key/value，支持二进制（含 `\0`），支持多版本与墓碑删除
- 一致性：单进程、单写者；所有写先在 WAL 落盘，再进内存表

---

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

**明确没有做**（也是面试时应该主动说的短板）：Compaction、Bloom Filter、Block Cache、迭代器/范围扫描、
WriteBatch、对外快照 API、文件锁、多进程支持。详见 [第 9 节](#9-已知限制)。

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
├── test_sstable.cc          # 早期阶段性测试（接口已变化，暂不参与构建）
├── test_db.cc               # 早期阶段性测试（手动跑，含 sleep 等待）
├── .github/workflows/build.yml  # CI：编译并运行 test_io / test_p0
├── makefile                 # test_io / test_p0 / test / asan / clean
├── LICENSE                  # MIT
└── README.md
```

---

## 7. 构建与测试

```bash
# 1) 主测试套件：SSTable/MemTable 四态、DB 基本读写、边界值、跨 flush、重启一致性、随机重启
make test_io && ./test_io

# 2) 崩溃注入 + 8 线程并发
make test_p0 && ./test_p0

# 3) 一条命令跑完上面两个
make test

# 4) ASan/UBSan 版本
make asan && ./test_io_asan

# 5) 清理
make clean
```

> 说明：`test_sstable.cc` / `test_db.cc` 是最早阶段写的，接口（`SSTableBuilder` 构造参数、
> `LookupResult` 返回值）已经变化，暂未适配，因此不在 `make test` 覆盖范围内。

测试覆盖点：

| 测试 | 覆盖内容 |
| --- | --- |
| `TestSSTableLookupStates` | Found / NotFound / Deleted / TooNew 四态、同 key 多版本、快照边界 |
| `TestMemTableLookupStates` | MemTable 侧同样的四态语义 |
| `TestDBBasic` | 覆盖写、删除、删除后复活、重复删除 |
| `TestDBBoundary` | 空 value、1 字节 key、1KB key、1MB value、含 `\0` 的二进制 key/value |
| `TestDBFlushBoundary` | `write_buffer=2KB` 强制多次 flush，跨层覆盖与删除，重启后仍生效 |
| `TestDBReopen` | 正常关闭后重开的数据一致性 |
| `TestDBRandomRestart` | 3000 次随机读写 + 随机重启，最终状态与内存 map 比对 |
| `test_p0` | 首记录篡改拒绝启动、尾部截断恢复、`sync_wal=false` 下析构兜底、8 线程并发 |

---

## 8. 接口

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

语义说明（面试常被追问）：

- `Get` 返回 `false` 表示"不存在 **或** 已删除"，当前无法区分；要区分需要引入 `Status`。
- `Put` 在 flush 失败时返回 `false`，但这条记录其实已经写进 WAL——属于"部分成功"，调用方重试是幂等的。
- 所有操作由一把 `std::mutex` 串行化，`Get` 期间也在锁内做磁盘 IO。

---

## 9. 已知限制

按"会被面试官追问"的顺序排列：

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

## 10. Roadmap

- [ ] Compaction：先 size-tiered（清理墓碑、控制文件数），再升级到 leveled（L0 → L1..Ln）
- [ ] Bloom Filter：每个 SST 一个 filter block，10 bit/key
- [ ] Block 化 SSTable + LRU Block Cache：索引从"每条记录"降到"每 4KB 一块"，点查 pread 从 7 次降到 2 次
- [ ] 后台 flush + 双 MemTable（`mem_` / `imm_`），把 flush 移出写锁
- [ ] `LOCK` 文件（`flock`）防多进程
- [ ] `Iterator` / 多路归并 / `WriteBatch` / 快照 API
- [ ] `bench.cc`：多线程 Put/Get、P50/P99、读放大与写放大
- [ ] 把 `bool` 换成 `Status`，CRC 损坏向上报错
- [ ] 崩溃测试脚本：`fork` 子进程 + 随机时刻 `SIGKILL`，父进程反复 Open 校验前缀

---

## 11. 设计取舍（FAQ）

**Q：为什么重放后要新建一个 WAL，而不是继续往旧文件 append？**
旧 WAL 尾部可能已被截断，中间留下空洞；继续 append 会写出结构不连续的文件。新建文件还能让
`log_number` 单调推进，从而整体删除旧文件，并保证重放出的数据一次性落盘。

**Q：为什么 flush 的提交点是 MANIFEST，而不是"rename 成功"？**
rename 只保证文件可见，不能表达"这个 SST 是否已被计入数据库状态"。崩溃可能发生在 rename 之后、
MANIFEST 写入之前，此时文件存在但数据仍应由 WAL 负责。把"哪些 SST 有效"收敛到 MANIFEST，
才能让恢复逻辑只依赖一个原子提交。

**Q：为什么索引放在文件尾部、且加载时全量读进内存？**
实现最简单、二分最快，适合当前"小数据量 + 快速验证"的目标。代价是内存 O(记录数)，已在 Roadmap
里用"块 + 稀疏索引 + Block Cache"替换。

**Q：为什么用大端编码，而 LevelDB 用小端？**
纯粹为了 hexdump 可读、与网络字节序一致；同机读写没有性能差异。崩溃恢复不依赖端序——CRC 覆盖的
就是落到盘上的字节。

---

## 12. 许可证

MIT，见 [LICENSE](LICENSE)。
