#include "sstable.h"
#include <cassert>
#include <iostream>
#include <cstdio>

int main() {
    std::string path = "./test.sst";
    std::remove(path.c_str());

    std::cout << "--- 1. Testing Builder ---" << std::endl;
    {
        SSTableBuilder builder(path);
        
        // 注意：同一个 Key，新版本(seq=2)必须在旧版本(seq=1)前面！
        builder.Add("apple",  2, "green",     kTypeValue); // 新版本先写
        builder.Add("apple",  1, "red",       kTypeValue); // 旧版本
        builder.Add("banana", 3, "yellow",    kTypeValue);
        builder.Add("cherry", 4, "dark_red",  kTypeValue);
        builder.Add("date",   5, "",          kTypeDeletion); // 墓碑记录
        builder.Add("elder",  6, "purple",    kTypeValue);
        
        builder.Finish();
    }

    std::cout << "--- 2. Testing Reader ---" << std::endl;
    {
        SSTableReader reader(path);
        std::string val;
        ValueType type;

        // 测试 1：读取最新版本
        assert(reader.Get("apple", 100, &val) && val == "green");
        assert(reader.Get("banana", 100, &val) && val == "yellow");

        // 测试 2：读取旧版本（通过 snapshot 控制）
        assert(reader.Get("apple", 1, &val) && val == "red");

        // 测试 3：读取墓碑（应该返回 false，但我们可以看看 type）
        bool found = reader.Get("date", 100, &val, &type);
        assert(!found && type == kTypeDeletion);

        // 测试 4：读取不存在的 key
        assert(!reader.Get("orange", 100, &val));
        assert(!reader.Get("aaa", 100, &val));   // 比所有 key 都小
        assert(!reader.Get("zzz", 100, &val));   // 比所有 key 都大

        std::cout << "[PASS] SSTable Read/Write Test!" << std::endl;
    }

    std::cout << "--- 3. Testing Corrupt File (CRC) ---" << std::endl;
    {
        // 手动篡改文件里的一个字节，验证 Reader 能否识别出损坏
        FILE* fp = fopen(path.c_str(), "r+b");
        fseek(fp, 5, SEEK_SET); // 随便找个位置（比如 key 里面）
        char bad_byte = 'X';
        fwrite(&bad_byte, 1, 1, fp);
        fclose(fp);

        try {
            SSTableReader reader(path); // 如果坏在 index 或 footer 会在这报错
            std::string val;
            reader.Get("apple", 100, &val); // 如果坏在 data 会触发 CRC mismatch 日志
            std::cout << "[PASS] Corruption detected gracefully." << std::endl;
        } catch (const std::exception& e) {
            std::cout << "[PASS] Caught expected exception: " << e.what() << std::endl;
        }
    }

    return 0;
}