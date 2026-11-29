#include "sstable.h"
#include "manifest.h"
#include <sys/stat.h>

void SSTableBuilder::Add(const std::string &key, uint64_t seq, const std::string &value, ValueType type)
{
    if (finished_) throw std::runtime_error("Builder already finished");
    max_seq_ = std::max(max_seq_, seq);

    //首先记录index
    IndexEntry entry;
    entry.key=key;
    entry.offset=current_offset;
    index_.push_back(std::move(entry));

    //[type: 1B][klen: 4B][key][vlen: 4B][value][seq: 8B] [crc32: 4B]

    char buf4[4],buf8[8]; 
    buf.clear();
    uint8_t t = static_cast<uint8_t>(type);
    uint32_t klen = static_cast<uint32_t>(key.size());
    uint32_t vlen = static_cast<uint32_t>(value.size());
    buf.reserve(1+4+klen+4+vlen+8+4);

    buf.push_back(static_cast<char>(t));

    EncodeFixed32(buf4,klen);
    buf.insert(buf.end(),buf4,buf4+4);
    buf.insert(buf.end(),key.begin(),key.end());

    EncodeFixed32(buf4,vlen);
    buf.insert(buf.end(),buf4,buf4+4);
    buf.insert(buf.end(),value.begin(),value.end());

    EncodeFixed64(buf8,seq);
    buf.insert(buf.end(),buf8,buf8+8);

    EncodeFixed32(buf4,CalculateCRC32(buf.data(),buf.size()));
    buf.insert(buf.end(),buf4,buf4+4);

    WriteRaw(buf.data(),buf.size());

}

void SSTableBuilder::Finish()
{
    if(finished_)return;
    uint64_t index_offset=current_offset;

    // 写 Index 块 格式：[klen(4B)][key][offset(8B)][CRC(4B)]

    buf.reserve(20);
    buf.clear();
    char buf4[4],buf8[8];

    for(const auto& entry:index_)
    {
        EncodeFixed32(buf4,(uint32_t)entry.key.size());
        buf.insert(buf.end(),buf4,buf4+4);
        buf.insert(buf.end(),entry.key.begin(),entry.key.end());
        EncodeFixed64(buf8,entry.offset);
        buf.insert(buf.end(),buf8,buf8+8);
        EncodeFixed32(buf4,CalculateCRC32(buf.data(),buf.size()));
        buf.insert(buf.end(),buf4,buf4+4);

        //写入文件
        WriteRaw(buf.data(),buf.size());
        buf.clear();
    }

    uint64_t index_size=current_offset-index_offset;

    //footer    [index_offset(8B)][index_size(8B)][max_seq(8B)][magic(8B)][CRC(4B)]
    buf.clear();
    EncodeFixed64(buf8, index_offset);
    buf.insert(buf.end(), buf8, buf8 + 8);
    EncodeFixed64(buf8, index_size);
    buf.insert(buf.end(), buf8, buf8 + 8);
    EncodeFixed64(buf8, max_seq_);
    buf.insert(buf.end(), buf8, buf8 + 8);
    uint64_t magic = 0x123456789ABCDEF0ULL; //防呆魔数
    EncodeFixed64(buf8, magic);
    buf.insert(buf.end(), buf8, buf8 + 8);


    // 计算前 32 字节 (8+8+8+8) 的 CRC
    EncodeFixed32(buf4, CalculateCRC32(buf.data(), buf.size()));
    buf.insert(buf.end(), buf4, buf4 + 4);

    
    WriteRaw(buf.data(), buf.size());

    if (::fsync(fd_) != 0) 
    {
        int e = errno;
        ::close(fd_); fd_ = -1;
        throw std::runtime_error("SSTable fsync failed: " + path_ +".tmp" +
                                 ": " + std::strerror(e));
    }
    if (::close(fd_) != 0) 
    {
        fd_ = -1;
        throw std::runtime_error("SSTable close failed: " + path_ +".tmp"+
                                 ": " + std::strerror(errno));
    }
    fd_ = -1;
    if (rename((path_+".tmp").c_str(),path_.c_str()) != 0) 
    {
        throw std::runtime_error("SSTable rename failed: " + path_ +".tmp" +
                                 " -> " + path_ + ": " + std::strerror(errno));
    }

    std::string err;
    if(!FsyncDir(dir_sst_path_,&err))
    {
        // 此时 rename 已成功但目录项未保证落盘。
        // 崩溃后可能：文件存在（正常）或不存在（下次启动 MANIFEST 无记录则视为孤儿）。
        // 无论哪种情况都不会破坏一致性，所以直接抛出即可。
        throw std::runtime_error("SSTable fsync dir failed: " + err);
    }

    finished_ = true;
}

void SSTableBuilder::WriteRaw(const char *data, size_t size)
{
    size_t left=size;
    const char* p=data;
    while(left>0)
    {
        ssize_t nw=write(fd_,p,left);
        if(nw<0)
        {
            if(errno==EINTR)continue;
            throw std::runtime_error("SSTable write failed");
        }
        p+=nw;
        left-=static_cast<size_t>(nw);
    }
    current_offset+=size;
}

int64_t SSTableReader::FindIndexOffset(const std::string& key) const 
{
    if (index_.empty()) return -1;
    int left = 0, right = index_.size() - 1;
    while (left <= right) {
        int mid = left + (right - left) / 2;
        if (index_[mid].key < key) 
        {
            left = mid + 1;
        } 
        else if (index_[mid].key > key) 
        {
            right = mid - 1;
        } 
        else 
        {
            // 因为可能存在同一个 key 的旧版本，我们要找最左边（最新）的那个
            right = mid - 1; 
        }
    }
    
    // 循环结束后，left 就是第一个 >= key 的位置
    if (left < (int)index_.size()) {
        return index_[left].offset;
    }
    return -1;
}
SSTableReader::SSTableReader(const std::string &path):path_(path)
{
    fd_=open(path.c_str(),O_RDONLY|O_CLOEXEC);
    if(fd_<0)
    {
        throw std::runtime_error("Failed to open SSTable: " + path_ + " : " + std::strerror(errno));
    }

    //read footer(last 36B)
    char footer[36];
    off_t file_size=lseek(fd_,0,SEEK_END);
    if(file_size<36||pread(fd_,footer,36,file_size-36)!=36)
    {
        ::close(fd_);
        throw std::runtime_error("Failed to read Footer or file too small: " + path_);
    }

    uint32_t store_footer_crc = DecodeFixed32(footer + 32);

    //CRC 验证footer
    //uint32_t store_footer_crc=DecodeFixed32(footer+32);
    if(CalculateCRC32(footer,32)!=store_footer_crc)
    {
        ::close(fd_);
        throw std::runtime_error("footer CRC error: "+path_);
    }
    // 验证 Magic
    uint64_t magic = DecodeFixed64(footer + 24);
    if (magic != 0x123456789ABCDEF0ULL) 
    {
        ::close(fd_);
        throw std::runtime_error("Bad SSTable Magic: " + path_);
    }

    index_offset = DecodeFixed64(footer);
    index_size = DecodeFixed64(footer + 8);
    max_seq_ = DecodeFixed64(footer + 16);

    //读取index加载入内存
    std::vector<char> index_buf(index_size);
    if(pread(fd_,index_buf.data(),index_size,index_offset)!=static_cast<ssize_t>(index_size))
    {
        ::close(fd_);
        throw std::runtime_error("Failed to read index: "+path_);
    }
    size_t pos = 0;
    while(pos<(size_t)index_size)
    {
        //Index 块 格式：[klen(4B)][key][offset(8B)][CRC(4B)]
        const size_t entry_start = pos;
        if(pos+4>index_size)break;
        uint32_t klen=DecodeFixed32(index_buf.data()+pos);
        pos+=4;

        if(pos+klen+8+4>index_size)break;
        std::string key(index_buf.data()+pos,klen);
        pos+=(size_t)klen;

        uint64_t offset=DecodeFixed64(index_buf.data()+pos);
        pos+=8;
        uint32_t crc=DecodeFixed32(index_buf.data()+pos);
        pos+=4;

        if(CalculateCRC32(index_buf.data()+entry_start,4+klen+8)!=crc)
        {
            close(fd_);
            throw std::runtime_error("SSTable index CRC mismatch: " + path_ +" key=" + key);
        }

        index_.push_back({std::move(key),offset});
    }

    if (index_.empty() && index_size > 0) 
    {
        close(fd_);
        throw std::runtime_error("SSTable index empty but index_size>0: " + path_);
    }
}

LookupResult SSTableReader::Get(const std::string &key, uint64_t snapshot, std::string *value, ValueType *type) const
{
    int64_t offset=FindIndexOffset(key);
    if (offset == -1) return LookupResult::kNotFound;

    off_t current_pos=offset;
    std::vector<char> record_buf;
    bool saw_too_new = false;
    while(current_pos<(off_t)index_offset)
    {
        //[type: 1B][klen: 4B][key][vlen: 4B][value][seq: 8B] [crc32: 4B]
        char buf4[4],buf8[8];
        uint8_t t;
        if(pread(fd_,&t,1,current_pos)!=1)break;
        current_pos+=1;

        if(pread(fd_,buf4,4,current_pos)!=4)break;
        uint32_t klen=DecodeFixed32(buf4);
        current_pos+=4;
        std::string read_key(klen,'\0');
        if(pread(fd_,read_key.data(),klen,current_pos)!=static_cast<ssize_t>(klen))break;
        current_pos+=klen;

        if(pread(fd_,buf4,4,current_pos)!=4)break;
        uint32_t vlen=DecodeFixed32(buf4);
        current_pos+=4;
        std::string read_value(vlen,'\0');
        if(pread(fd_,read_value.data(),vlen,current_pos)!=static_cast<ssize_t>(vlen))break;
        current_pos+=vlen;

        if(pread(fd_,buf8,8,current_pos)!=8)break;
        uint64_t seq=DecodeFixed64(buf8);
        current_pos+=8;

        if (::pread(fd_, buf4, 4, current_pos) != 4) break;
        uint32_t stored_crc = DecodeFixed32(buf4);
        current_pos += 4;

        record_buf.clear();
        record_buf.reserve(21+klen+vlen);
         record_buf.push_back(static_cast<char>(t));
        EncodeFixed32(buf4, klen);
        record_buf.insert(record_buf.end(), buf4, buf4 + 4);
        record_buf.insert(record_buf.end(), read_key.begin(), read_key.end());
        EncodeFixed32(buf4, vlen);
        record_buf.insert(record_buf.end(), buf4, buf4 + 4);
        record_buf.insert(record_buf.end(), read_value.begin(), read_value.end());
        EncodeFixed64(buf8, seq);
        record_buf.insert(record_buf.end(), buf8, buf8 + 8);

        if (CalculateCRC32(record_buf.data(), record_buf.size()) != stored_crc) 
        {
            std::fprintf(stderr, "[SSTable] Data CRC mismatch for key: %s\n", read_key.c_str());
            break; // 数据损坏
        }

        if (read_key == key) 
        {
            if (seq <= snapshot) 
            {
                if (type) *type = static_cast<ValueType>(t);
                if (static_cast<ValueType>(t) == kTypeDeletion) return LookupResult::kDeleted; // 墓碑
                if (value) *value = read_value;
                return LookupResult::kFound;
            }
            saw_too_new = true;
            continue;
        } 
        else if (read_key > key) 
        {
            break; // 越过了要找的 key
        }
    }
    return saw_too_new? LookupResult::kTooNew:LookupResult::kNotFound;
}
