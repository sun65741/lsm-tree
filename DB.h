#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <set>
#include<thread>
#include <dirent.h>
#include <algorithm>
#include "memtable.h"
#include "WAL.h"
#include "sstable.h"
#include "manifest.h"

static bool MakeDir(const std::string &p)
{
    if (::mkdir(p.c_str(), 0755) == 0)
        return true;
    return errno == EEXIST;
}
class DB
{
public:
    struct Options
    {
        std::string db_path = "./testdb";
        size_t write_buffer = 4 * 1024 * 1024; // 4MB
        bool sync_wal = true;
    };

    static DB *Open(const Options &opt) // 失败返回 nullptr
    {
        if (!MakeDir(opt.db_path))
        {
            std::fprintf(stderr, "[DB] mkdir %s failed: %s\n",
                         opt.db_path.c_str(), std::strerror(errno));
            return nullptr;
        }
        DB *db = new DB(opt);
        bool ok;
        try
        {
            std::lock_guard<std::mutex> lk(db->mu_);
            ok = db->RecoverLocked();
        }
        catch (const std::exception &e)
        {
            std::fprintf(stderr, "[DB] recover failed: %s\n", e.what());
            ok = false;
        }
        if (!ok)
        {
            delete db;
            return nullptr;
        }
        return db;
    }

    DB(const DB &) = delete;
    DB &operator=(const DB &) = delete;

    bool Put(const std::string &key, const std::string &value);
    bool Delete(const std::string &key);
    bool Get(const std::string &key, std::string *value);

    explicit DB(const Options &opt) : opt_(opt), last_seq_(0) {}
    ~DB()
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (wal_)
        {
            try
            {
                wal_->Sync();
            }
            catch (const std::exception &e)
            {
                std::fprintf(stderr, "[DB] ~DB sync failed: %s\n", e.what());
            }
        }
    }

    uint64_t GetLastSeq() const { return last_seq_; }

private:
    Options opt_;
    std::unique_ptr<WAL> wal_;
    std::unique_ptr<MemTable> mem_;
    mutable std::mutex mu_;
    uint64_t last_seq_=0;

    std::vector<std::unique_ptr<SSTableReader>> sstables_;

    uint64_t next_sst_number_ = 1; // SSTable 编号池
    uint64_t next_wal_number_ = 1; // WAL 编号池
                       
    std::string active_wal_path_;           // 记录当前正在写入的活跃 WAL 的路径

    ManifestState manifest_state_;          // MANIFEST 的内存镜像
    uint64_t current_wal_number_ = 0;       // 当前 active WAL 的编号（log_number 用它推进）
    bool flush_failed_ = false;             // flush 失败后拒绝后续写（阶段一保守策略）

    static uint64_t ParseFileNum(const std::string& name)  // 从 "000005.sst" 提 5
    {
        char* end = nullptr;
        errno = 0;
        unsigned long long n = std::strtoull(name.c_str(), &end, 10);
        if (errno == 0 && end != name.c_str() && *end == '.') 
        {
            return static_cast<uint64_t>(n);
        }
        return 0;
    }

    bool FlushMemTable(); 
    bool RecoverLocked();
    std::string MakeFileName(uint64_t num, const char* suffix) const 
    {
        char buf[64];
        snprintf(buf, sizeof(buf), "%s/%06llu.%s", opt_.db_path.c_str(), num, suffix);
        return std::string(buf);
    }
    
    std::string SSTPath(uint64_t num) const { return MakeFileName(num, "sst"); }
    std::string WalPath(uint64_t num) const { return MakeFileName(num, "log"); }

   
};