#pragma once
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>
enum ValueType {
    kTypeDeletion = 0,  // 墓碑：标记删除
    kTypeValue    = 1,  // 正常值
};
struct Node
{
    std::string key;
    uint64_t seq;
    ValueType type;
    std::string value;
    std::vector<Node*> next;
        
    Node(const std::string& k, uint64_t s, ValueType t, const std::string& v)
    : key(k), seq(s), type(t), value(v) {}
};
class SkipList
{
private:
    static const int kMaxHeight = 12;
    Node*  head_;    // head,不存数据
    int    level_;   // 当前有效层数
    size_t count_;
    static int CompareKeySeq(const std::string& ak, uint64_t as,const std::string& bk, uint64_t bs) 
    {
        int c = ak.compare(bk);
        if (c != 0) return c;
        if (as > bs) return -1;   // seq 大的排前面
        if (as < bs) return 1;
        return 0;
    }
  // 节点 n 是否严格排在 (key, seq) 之前
    static bool Less(Node* n, const std::string& key, uint64_t seq) 
    {
        return CompareKeySeq(n->key, n->seq, key, seq) < 0;
    }
    int RandomHeight() const
    {
        int h = 1;
        while (h < kMaxHeight && ((rand()>>8) % 4) == 0) ++h;
        return h;
    }
public:
    SkipList():level_(1),count_(0)
    {
        head_=new Node("",0,kTypeValue,"");
        head_->next.assign(kMaxHeight,nullptr);
    }
    ~SkipList() 
    {
        Node* n = head_;
        while (n) 
        {
        Node* next = n->next[0];
        delete n;
        n = next;
        }
    }
    // 插入一条记录。seq 必须单调递增（由调用保证）
    void Insert(const std::string& key, uint64_t seq, ValueType type,const std::string& value)
    {
        std::vector<Node*> p(kMaxHeight, head_);
        Node* x=head_;
        for(int i=level_-1;i>=0;--i)
        {
            while(x->next[i]!=nullptr&&Less(x->next[i],key,seq))
            {
                x=x->next[i];
            }
            p[i]=x;
        }
        int height=RandomHeight();
        Node* n=new Node(key,seq,type,value);
        n->next.assign(height,nullptr);
        for(int i=0;i<height;++i)
        {
            n->next[i]=p[i]->next[i];
            p[i]->next[i]=n;
        }
        level_=level_<height?height:level_;
        ++count_;
    }
    // 查找：返回 key 对应、且 seq <= snapshot
    // 命中墓碑时返回 false
    bool Find(const std::string& key, uint64_t snapshot,std::string* value, ValueType* type = nullptr) const
    {
        Node* x=head_;
        for(int i=level_-1;i>=0;--i)
        {
            while(x->next[i]!=nullptr&&Less(x->next[i],key,snapshot))
            {
                x=x->next[i];
            }
        }
        Node* n=x->next[0];
        if(n==nullptr||n->key!=key)return false;
        if(type) *type = n->type;
        if(n->type==kTypeDeletion)return false;
        if (value) *value = n->value;
        return true;
    }
    size_t Size() const { return count_; }

class Iterator
{
private:
    const SkipList* list_;
    Node* node_;
public:
    explicit Iterator(const SkipList* list):list_(list),node_(nullptr){}
    bool Valid(){return node_ !=nullptr;}
    void Next()
    {
        node_=node_->next[0];
    }
    void SeekToFirst(){node_=list_->head_->next[0];}

    void Seek(const std::string& key,uint64_t seq)  //跳到大于等于(key,seq)的第一个位置
    {
        Node* x = list_->head_;
        for (int i = list_->level_ - 1; i >= 0; --i) 
        {
            while (x->next[i] != nullptr && Less(x->next[i], key, seq)) 
            {
                x = x->next[i];
            }
        }
        node_ = x->next[0];
    }
    const std::string& key()   const {  return node_->key; }
    const std::string& value() const {  return node_->value; }
    uint64_t   seq()  const {  return node_->seq; }
    ValueType  type() const {  return node_->type; }
};
    Iterator* NewIterator()const {return new Iterator(this);}
};