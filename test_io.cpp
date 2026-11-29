#include "DB.h"
#include "memtable.h"
#include "sstable.h"
#include "slice.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <random>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>

int g_total = 0;
int g_failed = 0;

#define CHECK(cond, msg) do { \
    ++g_total; \
    if (!(cond)) { \
        std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, msg); \
        ++g_failed; \
    } \
} while (0)

// 不打印大字符串，只打印长度，避免 1MB value 刷屏
#define CHECK_STREQ(a, b, msg) do { \
    ++g_total; \
    std::string _a = (a), _b = (b); \
    if (_a != _b) { \
        std::fprintf(stderr, "[FAIL] %s:%d: %s (len_got=%zu len_want=%zu)\n", \
                     __FILE__, __LINE__, msg, _a.size(), _b.size()); \
        ++g_failed; \
    } \
} while (0)

static std::string MakeTempDir() {
    char tmpl[] = "/tmp/testio_XXXXXX";
    char* p = mkdtemp(tmpl);
    if (!p) { std::perror("mkdtemp"); std::exit(1); }
    return p;
}

static void RmRf(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d))) {
        if (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0) continue;
        std::string path = dir + "/" + e->d_name;
        struct stat st;
        if (stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) RmRf(path);
        else unlink(path.c_str());
    }
    closedir(d);
    rmdir(dir.c_str());
}

// ============================================================================
// 组 1：SSTableReader 四态（直测文件，不经过 DB）
// ============================================================================
static void TestSSTableLookupStates() {
    std::printf("[TEST] SSTableReader 四态\n");
    std::string dir = MakeTempDir();
    std::string sst_path = dir + "/000001.sst";

    // 内容：
    //   key="a": seq=20 (v2), seq=10 (v1)   ← 同 key 多版本，seq 降序
    //   key="b": seq=5 (v_b)
    //   key="c": seq=10 (tombstone)
    //   key="d": seq=30 (v_d)
    {
        SSTableBuilder b(dir,sst_path);
        b.Add("a", 20, "v2", kTypeValue);
        b.Add("a", 10, "v1", kTypeValue);
        b.Add("b", 5,  "v_b", kTypeValue);
        b.Add("c", 10, "",    kTypeDeletion);
        b.Add("d", 30, "v_d", kTypeValue);
        b.Finish();
    }

    SSTableReader r(sst_path);
    std::string v;
    ValueType t = kTypeValue;

    // a @ 100 → 最新 v2
    v.clear(); t = kTypeValue;
    CHECK(r.Get("a", 100, &v, &t) == LookupResult::kFound, "a@100 found");
    CHECK_STREQ(v, "v2", "a@100 value");
    CHECK(t == kTypeValue, "a@100 type");

    // a @ 15 → 跳过 seq=20，返回 seq=10 的 v1
    v.clear(); t = kTypeValue;
    CHECK(r.Get("a", 15, &v, &t) == LookupResult::kFound, "a@15 found");
    CHECK_STREQ(v, "v1", "a@15 value");

    // a @ 5 → 两版本都太新 → kTooNew，value/type 必须不动
    v = "SENTINEL"; t = kTypeDeletion;
    CHECK(r.Get("a", 5, &v, &t) == LookupResult::kTooNew, "a@5 too new");
    CHECK_STREQ(v, "SENTINEL", "a@5 value untouched");
    CHECK(t == kTypeDeletion, "a@5 type untouched");

    // b @ 3 → 5 > 3 → kTooNew
    v = "SENTINEL"; t = kTypeValue;
    CHECK(r.Get("b", 3, &v, &t) == LookupResult::kTooNew, "b@3 too new");
    CHECK_STREQ(v, "SENTINEL", "b@3 value untouched");

    // b @ 5 → 边界，正好可见
    v.clear();
    CHECK(r.Get("b", 5, &v, &t) == LookupResult::kFound, "b@5 found boundary");
    CHECK_STREQ(v, "v_b", "b@5 value");

    // c @ 10 → 墓碑可见
    t = kTypeValue;
    CHECK(r.Get("c", 10, &v, &t) == LookupResult::kDeleted, "c@10 deleted");
    CHECK(t == kTypeDeletion, "c@10 type=deletion");

    // c @ 5 → kTooNew
    CHECK(r.Get("c", 5, &v, &t) == LookupResult::kTooNew, "c@5 too new");

    // e 不存在 → kNotFound，value 不动
    v = "SENTINEL";
    CHECK(r.Get("e", 100, &v, &t) == LookupResult::kNotFound, "e not found");
    CHECK_STREQ(v, "SENTINEL", "e value untouched");

    RmRf(dir);
}

// ============================================================================
// 组 2：MemTable / SkipList 四态
// 如果你的 MemTable::Get 还是 bool 签名，删掉这个函数
// ============================================================================
static void TestMemTableLookupStates() {
    std::printf("[TEST] MemTable 四态\n");
    MemTable m;
    m.Put(Slice("a"), Slice("v1"), 10);
    m.Put(Slice("a"), Slice("v2"), 20);
    m.Put(Slice("b"), Slice("v_b"), 5);
    m.Delete(Slice("c"), 10);

    std::string v;
    ValueType t = kTypeValue;

    v.clear();
    CHECK(m.Get(Slice("a"), 100, &v, &t) == LookupResult::kFound, "mem a@100 found");
    CHECK_STREQ(v, "v2", "mem a@100 value");

    v.clear();
    CHECK(m.Get(Slice("a"), 15, &v, &t) == LookupResult::kFound, "mem a@15 found");
    CHECK_STREQ(v, "v1", "mem a@15 value");

    v = "SENTINEL";
    CHECK(m.Get(Slice("a"), 5, &v, &t) == LookupResult::kTooNew, "mem a@5 too new");
    CHECK_STREQ(v, "SENTINEL", "mem a@5 untouched");

    CHECK(m.Get(Slice("c"), 10, &v, &t) == LookupResult::kDeleted, "mem c@10 deleted");
    CHECK(t == kTypeDeletion, "mem c@10 type");

    CHECK(m.Get(Slice("z"), 100, &v, &t) == LookupResult::kNotFound, "mem z not found");
}

// ============================================================================
// 组 3：DB 基本读写
// ============================================================================
static void TestDBBasic() {
    std::printf("[TEST] DB 基本读写\n");
    std::string dir = MakeTempDir();
    DB::Options opt;
    opt.db_path = dir;
    opt.write_buffer = 1024 * 1024;
    opt.sync_wal = false;

    DB* db = DB::Open(opt);
    CHECK(db != nullptr, "open");
    if (!db) { RmRf(dir); return; }

    std::string v;

    CHECK(db->Put("k1", "v1"), "put k1");
    CHECK(db->Put("k2", "v2"), "put k2");
    CHECK(db->Get("k1", &v) && v == "v1", "get k1");
    CHECK(db->Get("k2", &v) && v == "v2", "get k2");

    CHECK(!db->Get("k3", &v), "get k3 missing");

    // 覆盖写
    CHECK(db->Put("k1", "v1_new"), "overwrite k1");
    CHECK(db->Get("k1", &v) && v == "v1_new", "get k1 new");

    // Delete
    CHECK(db->Delete("k2"), "delete k2");
    CHECK(!db->Get("k2", &v), "get k2 deleted");

    // Delete 后再 Put
    CHECK(db->Put("k2", "v2_reborn"), "reborn k2");
    CHECK(db->Get("k2", &v) && v == "v2_reborn", "get k2 reborn");

    // 重复 Delete
    CHECK(db->Delete("k2"), "delete k2 again");
    CHECK(!db->Get("k2", &v), "get k2 deleted again");

    delete db;
    RmRf(dir);
}

// ============================================================================
// 组 4：边界值（空 value / 长 key / 长 value / 二进制）
// ============================================================================
static void TestDBBoundary() {
    std::printf("[TEST] DB 边界值\n");
    std::string dir = MakeTempDir();
    DB::Options opt;
    opt.db_path = dir;
    opt.write_buffer = 4 * 1024 * 1024;
    opt.sync_wal = false;

    DB* db = DB::Open(opt);
    if (!db) { RmRf(dir); return; }
    std::string v;

    // 空 value
    CHECK(db->Put("empty_v", ""), "put empty value");
    CHECK(db->Get("empty_v", &v) && v.empty(), "get empty value");

    // 单字节 key
    CHECK(db->Put("a", "x"), "put 1-byte key");
    CHECK(db->Get("a", &v) && v == "x", "get 1-byte key");

    // 长 key (1KB)
    std::string long_k(1024, 'k');
    CHECK(db->Put(long_k, "long_k_v"), "put long key");
    CHECK(db->Get(long_k, &v) && v == "long_k_v", "get long key");

    // 长 value (1MB)
    std::string long_v(1024 * 1024, 'x');
    CHECK(db->Put("long_v", long_v), "put 1MB value");
    CHECK(db->Get("long_v", &v) && v == long_v, "get 1MB value");

    // 二进制 key/value（含 \0）
    std::string bin_k("\x00\x01\x02", 3);
    std::string bin_v("\x00\xff\x00\x01", 4);
    CHECK(db->Put(bin_k, bin_v), "put binary");
    CHECK(db->Get(bin_k, &v) && v == bin_v, "get binary");

    delete db;
    RmRf(dir);
}

// ============================================================================
// 组 5：跨 flush 边界（小 write_buffer 强制多次 flush）
// ============================================================================
static void TestDBFlushBoundary() {
    std::printf("[TEST] DB 跨 flush 边界\n");
    std::string dir = MakeTempDir();
    DB::Options opt;
    opt.db_path = dir;
    opt.write_buffer = 2048;  // 故意小，频繁 flush
    opt.sync_wal = false;

    DB* db = DB::Open(opt);
    if (!db) { RmRf(dir); return; }
    std::string v;

    for (int i = 0; i < 100; i++) {
        std::string k = "key_" + std::to_string(i);
        std::string val = "value_" + std::to_string(i) + "_" + std::string(50, 'x');
        CHECK(db->Put(k, val), "put during flush");
    }
    // 所有数据都在（部分在 memtable，部分在 SSTable）
    for (int i = 0; i < 100; i++) {
        std::string k = "key_" + std::to_string(i);
        std::string expected = "value_" + std::to_string(i) + "_" + std::string(50, 'x');
        CHECK(db->Get(k, &v) && v == expected, "get after flush");
    }

    // 覆盖早期的 key（很可能已在 SSTable 里）
    CHECK(db->Put("key_5", "key_5_v2"), "overwrite early key");
    CHECK(db->Get("key_5", &v) && v == "key_5_v2", "get overwritten key");

    // 删除早期的 key
    CHECK(db->Delete("key_10"), "delete early key");
    CHECK(!db->Get("key_10", &v), "get deleted early key");

    // 再重启一次，验证覆盖和删除在 SSTable 层仍生效
    delete db;
    db = DB::Open(opt);
    if (db) {
        CHECK(db->Get("key_5", &v) && v == "key_5_v2", "overwrite survives reopen");
        CHECK(!db->Get("key_10", &v), "delete survives reopen");
        delete db;
    } else {
        CHECK(false, "reopen after flush");
    }
    RmRf(dir);
}

// ============================================================================
// 组 6：重启一致性（正常关闭 + 重开）
// ============================================================================
static void TestDBReopen() {
    std::printf("[TEST] DB 重启一致性\n");
    std::string dir = MakeTempDir();
    DB::Options opt;
    opt.db_path = dir;
    opt.write_buffer = 2048;
    opt.sync_wal = false;

    std::map<std::string, std::string> expected;

    {
        DB* db = DB::Open(opt);
        if (!db) { RmRf(dir); return; }
        for (int i = 0; i < 50; i++) {
            std::string k = "k_" + std::to_string(i);
            std::string val = "v_" + std::to_string(i) + std::string(30, 'y');
            CHECK(db->Put(k, val), "put before reopen");
            expected[k] = val;
        }
        for (int i = 0; i < 10; i++) {
            std::string k = "k_" + std::to_string(i);
            CHECK(db->Delete(k), "del before reopen");
            expected.erase(k);
        }
        delete db;
    }

    {
        DB* db = DB::Open(opt);
        if (!db) { RmRf(dir); return; }
        std::string v;
        for (const auto& [k, val] : expected) {
            CHECK(db->Get(k, &v) && v == val, "get after reopen");
        }
        for (int i = 0; i < 10; i++) {
            std::string k = "k_" + std::to_string(i);
            CHECK(!db->Get(k, &v), "deleted after reopen");
        }
        delete db;
    }
    RmRf(dir);
}

// ============================================================================
// 组 7：随机 workload + 随机重启
// ============================================================================
static void TestDBRandomRestart() {
    std::printf("[TEST] DB 随机 workload + 重启\n");
    std::string dir = MakeTempDir();
    DB::Options opt;
    opt.db_path = dir;
    opt.write_buffer = 4096;
    opt.sync_wal = false;

    std::map<std::string, std::string> expected;
    std::mt19937 rng(12345);

    DB* db = DB::Open(opt);
    if (!db) { RmRf(dir); return; }

    int restarts = 0;
    for (int i = 0; i < 3000; i++) {
        std::string k = "key_" + std::to_string(rng() % 200);
        if (rng() % 10 < 7) {
            std::string val = "v_" + std::to_string(i);
            CHECK(db->Put(k, val), "rand put");
            expected[k] = val;
        } else {
            CHECK(db->Delete(k), "rand delete");
            expected.erase(k);
        }

        // 1/100 概率重启（模拟进程正常退出后重开）
        if (rng() % 100 == 0) {
            delete db;
            db = DB::Open(opt);
            if (!db) { RmRf(dir); return; }
            ++restarts;
        }
    }
    std::printf("    完成 %d 次重启\n", restarts);

    std::string v;
    for (const auto& [k, val] : expected) {
        CHECK(db->Get(k, &v) && v == val, "rand final get");
    }
    for (int i = 0; i < 200; i++) {
        std::string k = "key_" + std::to_string(i);
        if (expected.count(k) == 0) {
            CHECK(!db->Get(k, &v), "rand final absent");
        }
    }

    delete db;
    RmRf(dir);
}

// ============================================================================
int main() {
    TestSSTableLookupStates();
    TestMemTableLookupStates();   // 如 MemTable::Get 仍为 bool 签名，删掉此行
    TestDBBasic();
    TestDBBoundary();
    TestDBFlushBoundary();
    TestDBReopen();
    TestDBRandomRestart();

    std::printf("\n=== %s: %d/%d ===\n",
                g_failed ? "FAILED" : "ALL PASS",
                g_total - g_failed, g_total);
    return g_failed ? 1 : 0;
}