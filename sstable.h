#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <fcntl.h>
#include <unistd.h>
#include <cstring>
#include <stdexcept>
#include "slice.h"
#include "skiplist.h"
#include "WAL.h" 
struct IndexEntry {
    std::string key;
    uint64_t offset;
};  //每个key和他在文件中的偏移

class SSTableBuilder{
public:
    SSTableBuilder(const std::string& path):path_(path)
    {
        fd_=open(path.c_str(),O_WRONLY | O_CLOEXEC| O_CREAT | O_TRUNC,0644);
        if(fd_<0){
            throw std::runtime_error("Failed to create sstable"+path_+": "+std::strerror(errno));
        }
    }
    ~SSTableBuilder(){
        if (fd_ >= 0) ::close(fd_);
    }
    //按照key递增添加到文件
    void Add(const std::string& key,uint64_t seq,const std::string& value,ValueType type);

    void Finish();  //写完调用自动写index 和 footer

private:
    void WriteRaw(const char* data,size_t size);
    std::string path_;
    int fd_=-1;
    uint64_t current_offset=0;        //当前文件读到的位置
    std::vector<IndexEntry> index_;
    bool finished_=false;

};
class SSTableReader{
public:
    SSTableReader(const std::string& path);
    ~SSTableReader(){
        if (fd_ >= 0) ::close(fd_);
    }
    bool Get(const std::string& key, uint64_t snapshot, std::string* value, ValueType* type = nullptr) ;
private:

    std::string path_;
    int fd_ = -1;
    uint64_t index_offset;
    uint64_t index_size;
    std::vector<IndexEntry> index_; // 启动时从文件尾部加载进内存
    int FindIndexOffset(const std::string& key) const;
};