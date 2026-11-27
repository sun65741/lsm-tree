#include <iostream>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "DB.h"

// 清理测试目录
void CleanDir(const std::string& path) {
    std::string cmd = "rm -rf " + path;
    system(cmd.c_str());
}

int main() {
    const std::string db_path = "./test_db_flush";
    //CleanDir(db_path);

    DB::Options opt;
    opt.db_path = db_path;
    // 将 write_buffer 设得极小（比如 2KB），这样写几条就会触发 Flush
    opt.write_buffer = 2 * 1024; 
    opt.sync_wal = true;

    std::cout << "=== [Phase 1] 初始写入并触发自动 Flush ===" << std::endl;
    {
        DB* db = DB::Open(opt);
        assert(db != nullptr);

        // 连续写入 100 条数据
        for (int i = 0; i < 100; ++i) {
            std::string k = "key_" + std::to_string(i);
            std::string v = "value_" + std::to_string(i);
            assert(db->Put(k, v));
        }
        
        // 此时应该触发了多次 Flush，last_seq 应该是 100
        std::cout << "Current last_seq: " << db->GetLastSeq() << std::endl;
        

        // 在同一个 DB 实例中读取，验证跨 MemTable 和 SSTable 的查询
        for (int i = 0; i < 100; ++i) {
            std::string k = "key_" + std::to_string(i);
            std::string v;
            assert(db->Get(k, &v));
            assert(v == "value_" + std::to_string(i));
        }
        delete db;
    }
    sleep(5);
    std::cout << "=== [Phase 2] 重启 DB，验证从 SSTable 恢复 last_seq 及数据 ===" << std::endl;
    {
        DB* db = DB::Open(opt);
        assert(db != nullptr);

        // 理论上重启后，last_seq 必须从 SSTable 的 Footer 里恢复出来，等于 100
        std::cout << "Recovered last_seq: " << db->GetLastSeq() << std::endl;

        // 重启后验证所有数据是否都能读出来
        for (int i = 0; i < 100; ++i) {
            std::string k = "key_" + std::to_string(i);
            std::string v;
            assert(db->Get(k, &v));
            assert(v == "value_" + std::to_string(i));
        }

        // 写入一条新数据，验证 seq 是否连续（应该是 101）
        assert(db->Put("key_100", "value_100"));

        // 再删掉一条旧数据，验证墓碑机制在多文件中的表现
        assert(db->Delete("key_0"));
        
        delete db;
    }
    sleep(5);
    std::cout << "=== [Phase 3] 再次重启，验证删除及最新 seq ===" << std::endl;
    {
        DB* db = DB::Open(opt);
        assert(db != nullptr);

        std::cout << "Recovered last_seq: " << db->GetLastSeq() << std::endl;

        // 验证 key_100 存在
        std::string v;
        assert(db->Get("key_100", &v) && v == "value_100");
        std::cout<<db->GetLastSeq()<<std::endl;
        // 验证 key_0 已经被删除了（返回 false）
        assert(!db->Get("key_0", &v));

        delete db;
    }
    

    std::cout << "🎉 所有 DB Flush 与恢复测试通过！" << std::endl;
    return 0;
}