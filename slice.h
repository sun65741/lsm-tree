#pragma once
#include <cstring>
#include <string>
class Slice
{
private:
    const char* data_;
    size_t size_;
public:
    Slice():data_(""),size_(0){}
    Slice(const char* s):data_(s),size_(s?strlen(s):0){}
    Slice(const char* s,size_t l):data_(s),size_(l){}
    Slice(const std::string& s):data_(s.data()),size_(s.size()){}
    const char* data()const {return data_;}
    size_t size()const {return size_;}
    bool empty()const {return size_==0;}

    std::string Tostring() const { return std::string(data_, size_); }  //有真正需要再拷贝
    int compare(const Slice& b)const
    {
        size_t minl=size_<b.size_?size_:b.size_;
        int r = memcmp(data_, b.data_, minl);
        if (r != 0) return r;
        if (size_ < b.size_) return -1;
        if (size_ > b.size_) return 1;
        return 0;
    }  
};