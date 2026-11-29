#include "DB.h"

bool DB::Put(const std::string &key, const std::string &value)
{
    std::lock_guard<std::mutex> lk(mu_);
    if (flush_failed_) return false;   // 状态不一致，拒绝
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
    if (flush_failed_) return false;   // 状态不一致，拒绝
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
bool DB::Get(const std::string &key, std::string *value)        //要加快照查得增加快照参数
{
    ValueType type=kTypeValue;
    std::lock_guard<std::mutex> lk(mu_);

    auto r = mem_->Get(Slice(key), UINT64_MAX, value, &type);
    if (r == LookupResult::kFound)   return true;
    if (r == LookupResult::kDeleted) return false;
    

    //在查SStable（由新到旧）
    for(const auto& sst: sstables_)
    {
        LookupResult r = sst->Get(key, UINT64_MAX, value, &type);
        if (r==LookupResult::kFound) return true; // 找到了

        if (r==LookupResult::kDeleted) return false;
    }
    return false;
}

bool DB::RecoverLocked()
{

    // 1. 清空状态
    flush_failed_=false;
    sstables_.clear();
    mem_.reset(new MemTable());
    next_sst_number_ = 1;
    next_wal_number_ = 1;
    active_wal_path_.clear();
    current_wal_number_=0;
    manifest_state_=ManifestState{};

    //2. 读 MANIFEST
    bool manifest_exists = false;
    std::string err;
    if (!ReadManifest(opt_.db_path, &manifest_state_, &manifest_exists, &err)) 
    {
        std::fprintf(stderr, "[DB] ReadManifest failed: %s\n", err.c_str());
        return false;
    }
    if (!manifest_exists) 
    {
        // 全新 DB：初始化一个空 MANIFEST
        manifest_state_ = ManifestState{};
        if (!WriteManifest(opt_.db_path, manifest_state_, &err)) {
            std::fprintf(stderr, "[DB] init MANIFEST failed: %s\n", err.c_str());
            return false;
        }
    }

    // 3. 扫目录
    DIR* dir = opendir(opt_.db_path.c_str());
    if (!dir) return false;
    std::vector<std::string> sst_files, wal_files, tmp_files;
    struct dirent* entry;
    while ((entry = readdir(dir)) != nullptr) 
    {
        std::string name = entry->d_name;
        if (name.size() <= 4) continue;
        std::string ext = name.substr(name.size() - 4);
        if (ext == ".tmp") tmp_files.push_back(name);
        else if (ext == ".sst") sst_files.push_back(name);
        else if (ext == ".log") wal_files.push_back(name);
    }
    closedir(dir);

    // 4. 清理孤儿（先清后加载）
    //  所有 .tmp 一律删
    for (auto& f : tmp_files) ::unlink((opt_.db_path + "/" + f).c_str());

    // .sst 不在 valid_sstables 里 -> 删
    std::set<uint64_t> valid(manifest_state_.valid_sstables.begin(), manifest_state_.valid_sstables.end());
    for (auto& f : sst_files) 
    {
        uint64_t n = ParseFileNum(f);
        if (n == 0 || valid.find(n) == valid.end()) 
        {
            std::fprintf(stderr, "[DB] remove orphan sst: %s\n", f.c_str());
            ::unlink((opt_.db_path + "/" + f).c_str());
        }
    }

    // .log 编号 <= log_number -> 删
    for (auto& f : wal_files) 
    {
        uint64_t n = ParseFileNum(f);
        if (n > 0 && n <= manifest_state_.log_number) 
        {
            std::fprintf(stderr, "[DB] remove stale log: %s\n", f.c_str());
            ::unlink((opt_.db_path + "/" + f).c_str());
        }
    }
    FsyncDir(opt_.db_path, nullptr);

    // 5. 加载有效 SSTable（升序加载，头插 -> sstables_ 降序即最新在前）
    uint64_t max_sst_seq = 0;
    for (uint64_t n : manifest_state_.valid_sstables) 
    {
        std::string path = SSTPath(n);
        try {
            auto reader = std::make_unique<SSTableReader>(path);
            max_sst_seq = std::max(max_sst_seq, reader->MaxSeq());
            sstables_.insert(sstables_.begin(), std::move(reader));
            next_sst_number_ = std::max(next_sst_number_, n + 1);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[DB] load SSTable %s failed: %s\n",
                         path.c_str(), e.what());
            return false;   // MANIFEST 里记录的文件加载失败 = 真损坏
        }
    }

    // 6. 重放 WAL（编号 > log_number，按编号升序）
    std::sort(wal_files.begin(), wal_files.end());
    for (auto& f : wal_files) 
    {
        uint64_t n = ParseFileNum(f);
        if (n == 0 || n <= manifest_state_.log_number) continue;
        std::string path = opt_.db_path + "/" + f;
        try {
            WAL wal(path, opt_.sync_wal);
            WAL::ReplayResult r = wal.Replay<MemTable>(mem_.get(), max_sst_seq);
            next_wal_number_ = std::max(next_wal_number_, n + 1);
            if (r.stopped_on_error) 
            {
                if (r.last_good_off == 0) 
                {
                    std::fprintf(stderr, "[DB][FATAL] WAL %s corrupted at first record\n",
                                 path.c_str());
                    return false;
                }
                std::fprintf(stderr, "[DB] WAL %s tail corrupted, truncated at %lld\n",
                             path.c_str(), (long long)r.last_good_off);
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[DB] WAL replay failed for %s: %s\n",
                         path.c_str(), e.what());
            return false;
        }
    }

    // 7. 恢复 last_seq_
    last_seq_ = std::max(mem_->Bigseq(), max_sst_seq);

    // 8. 生成新 WAL，把重放出来的数据回写进去
    const uint64_t new_wal_num = next_wal_number_;
    const std::string new_wal_path = WalPath(new_wal_num);
    try {
        std::unique_ptr<WAL> new_wal(new WAL(new_wal_path, opt_.sync_wal));
        if (mem_->ApproximateMemoryUsage() != 0) 
        {
            std::unique_ptr<SkipList::Iterator> iter(mem_->NewIterator());
            for (iter->SeekToFirst(); iter->Valid(); iter->Next()) 
            {
                bool is_del = (iter->type() == kTypeDeletion);
                new_wal->Append(iter->key(), iter->value(), iter->seq(), is_del);
            }
            new_wal->Sync();   // 必须先落盘
        }
        wal_ = std::move(new_wal);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[DB] rebuild WAL failed: %s\n", e.what());
        ::unlink(new_wal_path.c_str());
        return false;
    }

    // 9. 提交 MANIFEST：log_number = new_wal_num - 1
    //（<= new_wal_num-1 的旧 WAL 已并入新 WAL，可删）
    ManifestState new_state = manifest_state_;
    new_state.log_number = (new_wal_num > 0) ? (new_wal_num - 1) : 0;
    if (!WriteManifest(opt_.db_path, new_state, &err)) 
    {
        std::fprintf(stderr, "[DB] update MANIFEST after replay failed: %s\n", err.c_str());
        ::unlink(new_wal_path.c_str());
        return false;
    }
    manifest_state_ = std::move(new_state);

    // 10. 删旧 WAL（编号 < new_wal_num）
    DIR* dir2 = opendir(opt_.db_path.c_str());
    if (dir2) {
        struct dirent* e2;
        while ((e2 = readdir(dir2)) != nullptr) {
            std::string name = e2->d_name;
            if (name.size() <= 4 || name.substr(name.size() - 4) != ".log") continue;
            uint64_t n = ParseFileNum(name);
            if (n > 0 && n < new_wal_num) {
                ::unlink((opt_.db_path + "/" + name).c_str());
            }
        }
        closedir(dir2);
    }
    FsyncDir(opt_.db_path, nullptr);

    // 11. 接管
    current_wal_number_ = new_wal_num;
    active_wal_path_ = new_wal_path;
    next_wal_number_ = new_wal_num + 1;
    return true;

}
/*WAL：{db_path}/000001.log

SSTable：{db_path}/000002.sst*/
bool DB::FlushMemTable()
{
    if(mem_->ApproximateMemoryUsage()==0)return true;
    if (flush_failed_) return false;   // 状态不一致，拒绝写
    
    //sstable filename
    uint64_t file_num=next_sst_number_;
    std::string filename =SSTPath(file_num);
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
    next_sst_number_ = file_num + 1;
    
    //更新MANIFEST（提交点）
    ManifestState new_state;
    new_state.log_number=std::max(manifest_state_.log_number,current_wal_number_);
    new_state.valid_sstables = manifest_state_.valid_sstables;
    new_state.valid_sstables.push_back(file_num);
    std::sort(new_state.valid_sstables.begin(), new_state.valid_sstables.end());

    std::string err;
    if (!WriteManifest(opt_.db_path, new_state, &err)) 
    {
        std::fprintf(stderr, "[DB] WriteManifest failed: %s\n", err.c_str());
        flush_failed_ = true;   // SSTable 文件已存在但 MANIFEST 未记录 -> 孤儿，重启时清理
        return false;
    }
    manifest_state_ = std::move(new_state);

    //将SStable加载入内存中
    try {
        std::unique_ptr<SSTableReader> reader = std::make_unique<SSTableReader>(filename);
        // 最新的文件放在最前面
        sstables_.insert(sstables_.begin(), std::move(reader));
    } catch (const std::exception& e) {
        // 刚写完却加载失败：要么磁盘问题，要么 Builder 写入有 bug。
        // MANIFEST 已提交，下次启动会加载失败 -> 进入只读保护
        std::fprintf(stderr, "[DB] Open new SSTable failed: %s\n", e.what());
        return false;
    }

    //  清空 MemTable
    mem_.reset(new MemTable());

    //  关闭并删除旧 WAL
    wal_.reset(); // 关闭文件描述符
    unlink(active_wal_path_.c_str());
    FsyncDir(opt_.db_path.c_str(),nullptr);

    uint64_t wal_num = next_wal_number_;
    std::string new_wal_path_ = WalPath(wal_num);
    try {
        wal_.reset(new WAL(new_wal_path_, opt_.sync_wal));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[DB] Reopen new WAL failed: %s\n", e.what());
        flush_failed_ = true;
        return false;
    }

    next_wal_number_=wal_num+1;
    current_wal_number_=wal_num;
    active_wal_path_=new_wal_path_;

    return true;
}