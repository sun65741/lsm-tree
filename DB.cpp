#include "DB.h"

bool DB::Put(const std::string &key, const std::string &value)
{
    std::lock_guard<std::mutex> lk(mu_);
    uint64_t seq = last_seq_ + 1;
    // 先写日志WAL
    try
    {
        wal_->Append(key, value, seq, false);
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "[DB] Put WAL failed: %s\n", e.what());
        return false;
    }
    // 在落入内存
    mem_->Put(Slice(key), Slice(value), seq);
    last_seq_ = seq;

    // 接下来如果mem大于opt的所设大小就准备刷盘
    return true;
}
bool DB::Delete(const std::string &key)
{
    std::lock_guard<std::mutex> lk(mu_);
    uint64_t seq = last_seq_ + 1;
    try
    {
        wal_->Append(key, std::string(), seq, true);
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "[DB] Delete WAL failed: %s\n", e.what());
        return false;
    }
    mem_->Delete(Slice(key), seq);
    last_seq_ = seq;
    return true;
}
bool DB::Get(const std::string &key, std::string *value)
{
    std::lock_guard<std::mutex> lk(mu_);
    return mem_->Get(Slice(key), UINT64_MAX, value);
}

bool DB::RecoverLocked()
{
    mem_.reset(new MemTable());
    try
    {
        // 构造函数 O_CREAT：文件不存在会建成空文件
        wal_.reset(new WAL(WalPath(), opt_.sync_wal));
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "[DB] open WAL failed: %s\n", e.what());
        return false;
    }

    WAL::ReplayResult r = wal_->Replay<MemTable>(mem_.get());
    if (r.stopped_on_error)
    {
        if (r.last_good_off == 0)
        {
            // 第一条就坏：无有效前缀，拒绝启动，让用户人工处理
            std::fprintf(stderr,
                         "[DB][FATAL] WAL corrupted at first record, "
                         "no valid prefix: path=%s\n",
                         WalPath().c_str());
            return false;
        }
        // 尾部损坏：截断后继续（数据丢失仅限最后几条未确认记录）
        std::fprintf(stderr,
                     "[DB] WAL tail corrupted, truncated at %lld (data after this point lost)\n",
                     static_cast<long long>(r.last_good_off));
    }

    last_seq_ = mem_->Bigseq();
    std::fprintf(stderr, "[DB] recovered %zu records, last_seq=%llu\n",
                 r.records_replayed,
                 static_cast<unsigned long long>(last_seq_));
    return true;
}
