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
bool SkipList::Find(const std::string &key, uint64_t snapshot, std::string *value, ValueType *type ) const
{
    Node *x = head_;
    for (int i = level_ - 1; i >= 0; --i)
    {
        while (x->next[i] != nullptr && Less(x->next[i], key, snapshot))
        {
            x = x->next[i];
        }
    }
    Node *n = x->next[0];
    if (n == nullptr || n->key != key || n->seq>snapshot)
        return false;
    if (n->type == kTypeDeletion)
    {
        *type=kTypeDeletion;
        return false;
    }
    if (value)
        *value = n->value;
    return true;
}
