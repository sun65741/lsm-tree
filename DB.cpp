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

    if(mem_->ApproximateMemoryUsage()>=opt_.write_buffer)
    {
        if (!FlushMemTable()) 
        {
            return false; // 刷盘失败（引发严重错误）
        }
    }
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

    if(mem_->ApproximateMemoryUsage()>=opt_.write_buffer)
    {
        if (!FlushMemTable()) 
        {
            return false; // 刷盘失败（引发严重错误）
        }
    }
    return true;
}
bool DB::Get(const std::string &key, std::string *value)
{
    ValueType type=kTypeValue;
    std::lock_guard<std::mutex> lk(mu_);
    if(mem_->Get(Slice(key), UINT64_MAX, value,&type)) return true;

    // 如果 mem_ 返回 false， type  Deletion，说明在内存里被删了，直接返回
    if (type == kTypeDeletion) return false; 

    //在查SStable（由新到旧）
    for(const auto& sst: sstables_)
    {
        if (sst->Get(key, UINT64_MAX, value, &type)) return true; // 找到了

        if (type == kTypeDeletion) return false;
    }

    return false;
}

bool DB::RecoverLocked()
{

    // 1. 清空状态
    sstables_.clear();
    mem_.reset(new MemTable());
    next_sst_number_ = 1;
    next_wal_number_ = 1;
    active_wal_path_.clear();
    uint64_t max_sst_seq = 0; 

    // 2. 扫描目录
    DIR* dir = opendir(opt_.db_path.c_str());
    if (!dir) return false;

    struct dirent* entry;
    std::vector<std::string> sst_files;
    std::vector<std::string> wal_files; 

    while ((entry = readdir(dir)) != nullptr) 
    {
        std::string name = entry->d_name;
        if (name.size() > 4) {
            std::string ext = name.substr(name.size() - 4);
            if (ext == ".sst") sst_files.push_back(name);
            else if (ext == ".log") wal_files.push_back(name);
        }
    }
    closedir(dir);

    // 3. 处理文件编号（同时考虑 sst 和 log）
    auto parse_file_num = [](const std::string& name) -> uint64_t {
        char* end = nullptr;
        errno = 0;
        unsigned long long n = std::strtoull(name.c_str(), &end, 10);
        if (errno == 0 && end != name.c_str() && *end == '.') {
            return static_cast<uint64_t>(n);
        }
        return 0;
    };

    // 4. 加载所有 SSTable（按文件名升序，倒序插入内存以保证最新的在前面）
    std::sort(sst_files.begin(), sst_files.end());
    for (const auto& f : sst_files) 
    {
        std::string full_path = opt_.db_path + "/" + f;
         try {
            auto reader = std::make_unique<SSTableReader>(full_path);
            // 更新最大 seq
            max_sst_seq = std::max(max_sst_seq, reader->MaxSeq());
            
            sstables_.insert(sstables_.begin(), std::move(reader));
            next_sst_number_ = std::max(next_sst_number_, parse_file_num(f) + 1);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[DB] Failed to load SSTable %s: %s\n", f.c_str(), e.what());
            return false; // 如果 SSTable 损坏，拒绝启动
        }
    }


    // 5. 重放 WAL
    std::sort(wal_files.begin(), wal_files.end());
    for (const auto& f : wal_files) 
    {
        std::string full_path = opt_.db_path + "/" + f;
        // 打开特定的 log 文件并重放
        try {
            WAL wal(full_path, opt_.sync_wal);
            WAL::ReplayResult r = wal.Replay<MemTable>(mem_.get(),max_sst_seq);

            next_wal_number_ = std::max(next_wal_number_, parse_file_num(f) + 1);

            if (r.stopped_on_error) {
                if (r.last_good_off == 0) {
                    std::fprintf(stderr, "[DB][FATAL] WAL corrupted at first record: %s\n", full_path.c_str());
                    return false;
                }
                std::fprintf(stderr, "[DB] WAL %s tail corrupted, truncated at %lld\n", 
                             full_path.c_str(), static_cast<long long>(r.last_good_off));
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[DB] WAL replay failed for %s: %s\n", full_path.c_str(), e.what());
            return false;
        }
    }

    // 6. 恢复 last_seq_ 
    last_seq_ = std::max(mem_->Bigseq(), max_sst_seq);

    // 7. 把重放出来的有效记录回写成新 WAL，再删旧 log
    const uint64_t new_wal_num = next_wal_number_;   // 必然 > 所有旧 log 编号
    const std::string new_wal_path = WalPath(new_wal_num);

    try {
        std::unique_ptr<WAL> new_wal(new WAL(new_wal_path, opt_.sync_wal));

        if(mem_->ApproximateMemoryUsage() != 0)
        {
            std::unique_ptr<SkipList::Iterator> iter(mem_->NewIterator());
            for (iter->SeekToFirst(); iter->Valid(); iter->Next()) 
            {
                bool is_del = (iter->type() == kTypeDeletion);
                new_wal->Append(iter->key(), iter->value(), iter->seq(), is_del);
            }
            new_wal->Sync();   // 关键：必须落盘之后才允许删旧文件
        }

        // 8. 删掉所有编号 < new_wal_num 的 log
        DIR* dir = opendir(opt_.db_path.c_str());
        if (!dir) return false;
        struct dirent* entry;
        while ((entry = readdir(dir)) != nullptr) {
            std::string name = entry->d_name;
            if (name.size() > 4 && name.substr(name.size() - 4) == ".tmp") 
            {
                unlink((opt_.db_path + "/" + name).c_str());
                continue;
            }
            if (name.size() <= 4 || name.substr(name.size() - 4) != ".log") continue;
            uint64_t n = parse_file_num(name);
            if (n > 0 && n < new_wal_num) {
                unlink((opt_.db_path + "/" + name).c_str());
            }
        }
        closedir(dir);

        // 9. 接管新 WAL
        wal_ = std::move(new_wal);
        active_wal_path_ = new_wal_path;
        next_wal_number_ = new_wal_num + 1;

    } catch (const std::exception& e) {
        std::fprintf(stderr, "[DB] rebuild WAL failed: %s\n", e.what());
        unlink(new_wal_path.c_str());   // 清掉半截文件，旧 log 还在，下次照样能恢复
        return false;
    }
    return true;

}
/*WAL：{db_path}/000001.log

SSTable：{db_path}/000002.sst*/
bool DB::FlushMemTable()
{

    if(mem_->ApproximateMemoryUsage()==0)return true;
    
    //sstable filename
    uint64_t file_num=next_sst_number_++;
    char filename[64];
    snprintf(filename, sizeof(filename), "%s/%06llu.sst", opt_.db_path.c_str(), file_num);
    //将memtable写入SStable
    try{
        SSTableBuilder builder(opt_.db_path,filename);
        std::unique_ptr<SkipList::Iterator> iter(mem_->NewIterator());

        for (iter->SeekToFirst(); iter->Valid(); iter->Next())
        {
            builder.Add(iter->key(), iter->seq(), iter->value(), iter->type());
        }
        builder.Finish();
    }catch (const std::exception& e) {
        std::fprintf(stderr, "[DB] Flush SSTable failed: %s\n", e.what());
        return false; 
    }
    //将SStable加载入内存中
    try {
        std::unique_ptr<SSTableReader> reader = std::make_unique<SSTableReader>(filename);
        // 最新的文件放在最前面
        sstables_.insert(sstables_.begin(), std::move(reader));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[DB] Open new SSTable failed: %s\n", e.what());
        return false;
    }
    //  清空 MemTable
    mem_.reset(new MemTable());

    //  关闭并删除旧 WAL
    wal_.reset(); // 关闭文件描述符
    unlink(active_wal_path_.c_str());
    /*DIR* dir = opendir(opt_.db_path.c_str());
    if (dir) 
    {
        struct dirent* entry;
        while ((entry = readdir(dir)) != nullptr) 
        {
            std::string name = entry->d_name;
            if (name.size() > 4 && name.substr(name.size() - 4) == ".log") 
            {
                unlink((opt_.db_path + "/" + name).c_str());
            }
        }
        closedir(dir);
    }*/

    try {
        uint64_t wal_num = next_wal_number_++;
        active_wal_path_ = WalPath(wal_num);
        wal_.reset(new WAL(active_wal_path_, opt_.sync_wal));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[DB] Reopen new WAL failed: %s\n", e.what());
        return false;
    }

    return true;
}