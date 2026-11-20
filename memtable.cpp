#include <cstdint>
#include <string>
#include <mutex>
#include<iostream>
#include <cassert>
#include "slice.h"
#include "skiplist.h"
#include "WAL.h"
static size_t ApproximateEntrySize(const Slice& key, const Slice& value)  // 估算一条记录占多少内存。拿不到 SkipList::Node 的 sizeof
{
  // key + value + seq(8) + type(1) + 指针数组/vector 开销，取 32 打底
  return key.size() + value.size() + 32;
}
class MemTable
{
private:
    mutable std::mutex mu_;
    SkipList table_;
    size_t mem_usage_;
    uint64_t big_seq_; //memtable见过的最大seq

    uint64_t AddEntry(const Slice& key, const Slice& value,uint64_t seq,ValueType type= kTypeValue)
    {
        std::lock_guard<std::mutex> lk(mu_);
        table_.Insert(key.Tostring(),seq,type,value.Tostring());
        mem_usage_+=ApproximateEntrySize(key,value);
        if (seq > big_seq_) big_seq_ = seq;
        return seq;
    }
public:
    MemTable() :mem_usage_(0),big_seq_(0) {}
    uint64_t Put(const Slice& key, const Slice& value,uint64_t seq)
    {

        return AddEntry(key,value,seq);
    }
    bool Get(const Slice& key,uint64_t snapshot,std::string* value)const
    {
        std::lock_guard<std::mutex> lk(mu_);
        return table_.Find(key.data(),snapshot,value);
    }
    uint64_t Delete(const Slice& key,uint64_t seq)
    {
        return AddEntry(key,Slice(),seq,kTypeDeletion);
    }
    size_t ApproximateMemoryUsage() const 
    {
        std::lock_guard<std::mutex> lk(mu_);
        return mem_usage_;
    }
    uint64_t Bigseq()
    {
        std::lock_guard<std::mutex> lk(mu_);
        return big_seq_;
    }
    SkipList::Iterator* NewIterator() const 
    {
        std::lock_guard<std::mutex> lk(mu_);
        return table_.NewIterator();
    }
};
int main()
{
  MemTable m;
m.Put("c", "3",1);      // seq=1
m.Put("a", "1",2);      // seq=2
m.Put("b", "2",3);      // seq=3
m.Put("a", "1-new",4);  // seq=4
m.Delete("b",5);        // seq=5

auto it = m.NewIterator();
it->SeekToFirst();
while (it->Valid()) {
  std::cout << it->key() << " -> " << it->value()
            << " (seq=" << it->seq()
            << ", del=" << (it->type() == kTypeDeletion) << ")\n";
  it->Next();
}
delete it;
    return 0;
}