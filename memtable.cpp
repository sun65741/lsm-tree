#include "memtable.h"
namespace {
    size_t ApproximateEntrySize(const Slice& key, const Slice& value) {
        return key.size() + value.size() + 32;
    }
}

uint64_t MemTable::AddEntry(const Slice &key, const Slice &value, uint64_t seq, ValueType type )
{
    std::lock_guard<std::mutex> lk(mu_);
    table_.Insert(key.Tostring(), seq, type, value.Tostring());
    mem_usage_ += ApproximateEntrySize(key, value);
    if (seq > big_seq_)
        big_seq_ = seq;
    return seq;
}
uint64_t MemTable::Put(const Slice &key, const Slice &value, uint64_t seq)
{

    return AddEntry(key, value, seq);
}
LookupResult MemTable::Get(const Slice &key, uint64_t snapshot, std::string *value, ValueType* type) const
{
    std::lock_guard<std::mutex> lk(mu_);
    return table_.Find(key.Tostring(), snapshot, value,type);
}
uint64_t MemTable::Delete(const Slice &key, uint64_t seq)
{
    return AddEntry(key, Slice(), seq, kTypeDeletion);
}
size_t MemTable::ApproximateMemoryUsage() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return mem_usage_;
}
uint64_t MemTable::Bigseq()
{
    std::lock_guard<std::mutex> lk(mu_);
    return big_seq_;
}
SkipList::Iterator *MemTable::NewIterator() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return table_.NewIterator();
}
