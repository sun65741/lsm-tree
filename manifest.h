#pragma once
#include <cstdint>
#include <string>
#include <vector>

// 持久化的元信息：当前有效 SSTable 集合 + WAL 水位线
struct ManifestState {
    uint64_t log_number = 0;               // <= log_number 的 .log 数据已被某个 .sst 覆盖
    std::vector<uint64_t> valid_sstables;  // 编号（文件名前缀）升序
};

// fsync 一个目录（Linux 下保证目录项落盘）
bool FsyncDir(const std::string& dir, std::string* err);

// 原子写：dir/MANIFEST.tmp -> fsync -> rename -> fsync(dir)
bool WriteManifest(const std::string& dir, const ManifestState& state, std::string* err);

// 读：不存在时 *exists = false，state 保持默认值，返回 true
bool ReadManifest(const std::string& dir, ManifestState* state, bool* exists, std::string* err);