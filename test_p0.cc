#include "DB.h"
static void RmDir(const std::string& p) {
    std::string cmd = "rm -rf " + p;
    (void)!system(cmd.c_str());
}

// ---------------- Test1：空库 → 写 → 重启读（验证 P0-3 Sync + P0-4 Replay 重开） ----------------
static void Test1_Basic() {
    const std::string path = "./_t1";
    RmDir(path);
    DB::Options opt;
    opt.db_path  = path;
    opt.sync_wal = true;

    {
        DB* db = DB::Open(opt);
        assert(db && "Test1: open failed");
        for (int i = 0; i < 100; ++i)
            assert(db->Put("key" + std::to_string(i),
                           "val" + std::to_string(i)));
        delete db;   // ~DB → wal_->Sync()
    }
    {
        DB* db = DB::Open(opt);
        assert(db && "Test1: reopen failed");
        for (int i = 0; i < 100; ++i) {
            std::string got;
            assert(db->Get("key" + std::to_string(i), &got));
            assert(got == "val" + std::to_string(i) && "Test1: value mismatch");
        }
        delete db;
    }
    std::printf("[PASS] Test1_Basic\n");
}

// ---------------- Test2：首记录损坏 → Open 必须返回 nullptr（验证 P0-5） ----------------
static void Test2_FirstRecordCorrupt() {
    const std::string path = "./_t2";
    RmDir(path);
    DB::Options opt;
    opt.db_path = path;

    {   // 建一个空 WAL
        DB* db = DB::Open(opt);
        assert(db && "Test2: initial open failed");
        delete db;
    }
    // 往 WAL 头部塞非法 type（首字节 0xFF）
    std::string cmd = "printf '\\xFF\\xFF\\xFF\\xFF' >> " + path + "/000001.log";
    (void)!system(cmd.c_str());

    DB* db = DB::Open(opt);
    assert(db == nullptr && "Test2: corrupted WAL should refuse to open");
    std::printf("[PASS] Test2_FirstRecordCorrupt\n");
}

// ---------------- Test3：尾部损坏 → 截断，前缀保留（验证 P0-5 的另一半） ----------------
static void Test3_TailCorrupt() {
    const std::string path = "./_t3";
    RmDir(path);
    DB::Options opt;
    opt.db_path = path;

    {
        DB* db = DB::Open(opt);
        assert(db && "Test3: initial open failed");
        for (int i = 0; i < 10; ++i)
            assert(db->Put("k" + std::to_string(i),
                           "v" + std::to_string(i)));
        delete db;
    }
    // 截掉最后 3 字节：最后一条记录 CRC 不完整
    std::string cmd = "truncate -s -3 " + path + "/000001.log";
    (void)!system(cmd.c_str());

    DB* db = DB::Open(opt);
    assert(db && "Test3: tail-corrupt WAL should still open");
    for (int i = 0; i < 9; ++i) {           // 前 9 条必须在
        std::string got;
        assert(db->Get("k" + std::to_string(i), &got));
        assert(got == "v" + std::to_string(i));
    }
    // 第 10 条可能丢失，但**不能崩**
    std::string dummy;
    (void)db->Get("k9", &dummy);
    delete db;
    std::printf("[PASS] Test3_TailCorrupt\n");
}

// ---------------- Test4：并发 + sync_wal=false → 退出前 Sync 必须兜住（P0-3 + P0-6） ----------------
static void Test4_Concurrent() {
    const std::string path = "./_t4";
    RmDir(path);
    DB::Options opt;
    opt.db_path  = path;
    opt.sync_wal = false;       // 关键：不 per-Put sync，靠 ~DB 兜底

    constexpr int kThreads = 8;
    constexpr int kPer     = 200;

    {
        DB* db = DB::Open(opt);
        assert(db && "Test4: open failed");
        std::vector<std::thread> ts;
        for (int t = 0; t < kThreads; ++t) {
            ts.emplace_back([&, t] {
                for (int i = 0; i < kPer; ++i) {
                    std::string k = "t" + std::to_string(t) + "_" + std::to_string(i);
                    assert(db->Put(k, k));
                }
            });
        }
        for (auto& th : ts) th.join();
        delete db;             // ← 这里必须把所有未 sync 的数据刷下去
    }
    {   // 重启验证：如果 ~DB 没 Sync，这里会大面积丢
        DB* db = DB::Open(opt);
        assert(db && "Test4: reopen failed");
        for (int t = 0; t < kThreads; ++t)
            for (int i = 0; i < kPer; ++i) {
                std::string k = "t" + std::to_string(t) + "_" + std::to_string(i);
                std::string got;
                assert(db->Get(k, &got) && "Test4: lost after restart");
                assert(got == k);
            }
        delete db;
    }
    std::printf("[PASS] Test4_Concurrent\n");
}

int main() {
    Test1_Basic();
    Test2_FirstRecordCorrupt();
    Test3_TailCorrupt();
    Test4_Concurrent();
    std::printf("ALL PASS\n");
    return 0;
}