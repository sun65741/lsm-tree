#pragma once
#include <cstdint>
#include <string>
#include <mutex>
#include<iostream>
#include <cassert>
#include "slice.h"
#include "skiplist.h"
#include "WAL.h"

class MemTable
{
private:
    mutable std::mutex mu_;
    SkipList table_;
    size_t mem_usage_;
    uint64_t big_seq_; //memtable见过的最大seq

    uint64_t AddEntry(const Slice& key, const Slice& value,uint64_t seq,ValueType type= kTypeValue);

public:

    MemTable() :mem_usage_(0),big_seq_(0) {}

    uint64_t Put(const Slice& key, const Slice& value,uint64_t seq);

    LookupResult Get(const Slice& key,uint64_t snapshot,std::string* value,ValueType *type)const;

    uint64_t Delete(const Slice& key,uint64_t seq);

    size_t ApproximateMemoryUsage() const ;

    uint64_t Bigseq();

    SkipList::Iterator* NewIterator() const ;
};
