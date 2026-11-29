#include "skiplist.h"

int SkipList::RandomHeight() const
{
    // thread_local：每个线程独立 RNG，无需加锁；初始化只做一次
    static thread_local std::mt19937 rng(std::random_device{}());
    static thread_local std::uniform_int_distribution<int> dist(0, 3);

    int h = 1;
    while (h < kMaxHeight && dist(rng) == 0)
        ++h;
    return h;
}

// 插入一条记录。seq 必须单调递增（由调用保证）
void SkipList::Insert(const std::string &key, uint64_t seq, ValueType type, const std::string &value)
{
    std::vector<Node *> p(kMaxHeight, head_);
    Node *x = head_;
    for (int i = level_ - 1; i >= 0; --i)
    {
        while (x->next[i] != nullptr && Less(x->next[i], key, seq))
        {
            x = x->next[i];
        }
        p[i] = x;
    }
    Node* dup = x->next[0];
    if (dup != nullptr && CompareKeySeq(dup->key,dup->seq, key, seq)==0) {
        return;                
    }
    int height = RandomHeight();
    Node *n = new Node(key, seq, type, value);
    n->next.assign(height, nullptr);
    for (int i = 0; i < height; ++i)
    {
        n->next[i] = p[i]->next[i];
        p[i]->next[i] = n;
    }
    level_ = level_ < height ? height : level_;
    ++count_;
}
// 查找：返回 key 对应、且 seq <= snapshot
// 命中墓碑时返回 false
LookupResult SkipList::Find(const std::string &key, uint64_t snapshot, std::string *value, ValueType *type ) const
{
    Node *x = head_;
    for (int i = level_ - 1; i >= 0; --i)
    {
        while (x->next[i] != nullptr && Less(x->next[i], key, UINT64_MAX))
        {
            x = x->next[i];
        }
    }
    x = x->next[0];

    bool seen_key = false;                          
    while (x != nullptr && x->key == key) 
    {
        seen_key = true;
        if (x->seq <= snapshot) 
        {                   // 找到 ≤ snapshot 的版本
            if (type) *type = x->type;
            if (x->type == kTypeDeletion) return LookupResult::kDeleted;
            if (value) *value = x->value;
            return LookupResult::kFound;
        }
        x = x->next[0];                             // seq > snapshot，继续看更旧的
    }


    if (seen_key) return LookupResult::kTooNew;     //  见过 key 但都太新
    return LookupResult::kNotFound; 

}
