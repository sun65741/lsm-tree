#include "WAL.h"
uint32_t CalculateCRC32(const char *data, size_t len)
{
    uint32_t crc = 0xffffffff;
    for (size_t i = 0; i < len; ++i)
    {
        uint8_t byte = static_cast<uint8_t>(static_cast<unsigned char>(data[i]));
        crc = (crc >> 8) ^ (CRCTable[(byte ^ crc) & 0xffu]);
    }
    return crc ^ 0xffffffffu;
}

void WAL::CloseFd()
{
    if (fd_ >= 0)
    {
        ::close(fd_); // 注意：close 之后 fd_ 置 -1，返回值通常忽略
        fd_ = -1;
    }
}
void WAL::TruncateTo(std::streamoff off) const
{
    if (off < 0)
        return;
    if (::truncate(path_.c_str(), static_cast<off_t>(off)) != 0)
    {
        std::fprintf(stderr,
                     "[WAL][ERROR] truncate failed: path=%s, off=%lld, errno=%d (%s)\n",
                     path_.c_str(),
                     static_cast<long long>(off),
                     errno,
                     std::strerror(errno));
    }
}

void WAL::Sync()
{
    if (fd_ < 0)
        return;
    if (fdatasync(fd_) != 0)
    {
        throw std::runtime_error("WAL fdatasync failed: " + path_ +
                                 ": " + std::strerror(errno));
    }
}

void WAL::Append(const std::string &key, const std::string &value, uint64_t seq, bool is_delete)
{

    //[type: 1B][klen: 4B][key][vlen: 4B][value][seq: 8B] [crc32: 4B]
    constexpr uint32_t kMaxKeyLen = 64 * 1024;
    constexpr uint32_t kMaxValueLen = 64 * 1024 * 1024;
    if (key.size() > kMaxKeyLen)
        throw std::runtime_error("WAL: key too large");
    if (value.size() > kMaxValueLen)
        throw std::runtime_error("WAL: value too large");

    uint8_t type = is_delete ? 0 : 1;
    uint32_t klen = static_cast<uint32_t>(key.size());
    uint32_t vlen = static_cast<uint32_t>(value.size());

    std::vector<char> buf;
    buf.reserve(1 + 4 + klen + 4 + vlen + 4+8);
    buf.push_back(static_cast<char>(type));

    char tmp[4];
    EncodeFixed32(tmp, klen);
    buf.insert(buf.end(), tmp, tmp + 4);
    buf.insert(buf.end(), key.begin(), key.end());

    EncodeFixed32(tmp, vlen);
    buf.insert(buf.end(), tmp, tmp + 4);
    buf.insert(buf.end(), value.begin(), value.end());

    char tmp8[8];
    EncodeFixed64(tmp8, seq);
    buf.insert(buf.end(), tmp8, tmp8 + 8);

    EncodeFixed32(tmp, CalculateCRC32(buf.data(), buf.size()));
    buf.insert(buf.end(), tmp, tmp + 4);

    // 循环写完
    if (!WriteAll(fd_, buf.data(), buf.size()))
    {
        throw std::runtime_error("WAL write failed: " + path_ +
                                 ": " + std::strerror(errno));
    }

    // 真正落盘
    if (sync_ && ::fdatasync(fd_) != 0)
    {
        throw std::runtime_error("WAL fdatasync failed: " + path_ +
                                 ": " + std::strerror(errno));
    }
}