#pragma once
#include <fcntl.h>
#include <unistd.h>
#include <sys/types.h>
#include <cerrno>
#include <cstring>
#include <cstdio>
#include <string>
#include <vector>
#include <cstdint>
#include <cstddef>
#include <stdexcept>
static const uint32_t CRCTable[256] = {
    0x00000000u, 0x77073096u, 0xEE0E612Cu, 0x990951BAu,
    0x076DC419u, 0x706AF48Fu, 0xE963A535u, 0x9E6495A3u,
    0x0EDB8832u, 0x79DCB8A4u, 0xE0D5E91Eu, 0x97D2D988u,
    0x09B64C2Bu, 0x7EB17CBDu, 0xE7B82D07u, 0x90BF1D91u,
    0x1DB71064u, 0x6AB020F2u, 0xF3B97148u, 0x84BE41DEu,
    0x1ADAD47Du, 0x6DDDE4EBu, 0xF4D4B551u, 0x83D385C7u,
    0x136C9856u, 0x646BA8C0u, 0xFD62F97Au, 0x8A65C9ECu,
    0x14015C4Fu, 0x63066CD9u, 0xFA0F3D63u, 0x8D080DF5u,
    0x3B6E20C8u, 0x4C69105Eu, 0xD56041E4u, 0xA2677172u,
    0x3C03E4D1u, 0x4B04D447u, 0xD20D85FDu, 0xA50AB56Bu,
    0x35B5A8FAu, 0x42B2986Cu, 0xDBBBC9D6u, 0xACBCF940u,
    0x32D86CE3u, 0x45DF5C75u, 0xDCD60DCFu, 0xABD13D59u,
    0x26D930ACu, 0x51DE003Au, 0xC8D75180u, 0xBFD06116u,
    0x21B4F4B5u, 0x56B3C423u, 0xCFBA9599u, 0xB8BDA50Fu,
    0x2802B89Eu, 0x5F058808u, 0xC60CD9B2u, 0xB10BE924u,
    0x2F6F7C87u, 0x58684C11u, 0xC1611DABu, 0xB6662D3Du,
    0x76DC4190u, 0x01DB7106u, 0x98D220BCu, 0xEFD5102Au,
    0x71B18589u, 0x06B6B51Fu, 0x9FBFE4A5u, 0xE8B8D433u,
    0x7807C9A2u, 0x0F00F934u, 0x9609A88Eu, 0xE10E9818u,
    0x7F6A0DBBu, 0x086D3D2Du, 0x91646C97u, 0xE6635C01u,
    0x6B6B51F4u, 0x1C6C6162u, 0x856530D8u, 0xF262004Eu,
    0x6C0695EDu, 0x1B01A57Bu, 0x8208F4C1u, 0xF50FC457u,
    0x65B0D9C6u, 0x12B7E950u, 0x8BBEB8EAu, 0xFCB9887Cu,
    0x62DD1DDFu, 0x15DA2D49u, 0x8CD37CF3u, 0xFBD44C65u,
    0x4DB26158u, 0x3AB551CEu, 0xA3BC0074u, 0xD4BB30E2u,
    0x4ADFA541u, 0x3DD895D7u, 0xA4D1C46Du, 0xD3D6F4FBu,
    0x4369E96Au, 0x346ED9FCu, 0xAD678846u, 0xDA60B8D0u,
    0x44042D73u, 0x33031DE5u, 0xAA0A4C5Fu, 0xDD0D7CC9u,
    0x5005713Cu, 0x270241AAu, 0xBE0B1010u, 0xC90C2086u,
    0x5768B525u, 0x206F85B3u, 0xB966D409u, 0xCE61E49Fu,
    0x5EDEF90Eu, 0x29D9C998u, 0xB0D09822u, 0xC7D7A8B4u,
    0x59B33D17u, 0x2EB40D81u, 0xB7BD5C3Bu, 0xC0BA6CADu,
    0xEDB88320u, 0x9ABFB3B6u, 0x03B6E20Cu, 0x74B1D29Au,
    0xEAD54739u, 0x9DD277AFu, 0x04DB2615u, 0x73DC1683u,
    0xE3630B12u, 0x94643B84u, 0x0D6D6A3Eu, 0x7A6A5AA8u,
    0xE40ECF0Bu, 0x9309FF9Du, 0x0A00AE27u, 0x7D079EB1u,
    0xF00F9344u, 0x8708A3D2u, 0x1E01F268u, 0x6906C2FEu,
    0xF762575Du, 0x806567CBu, 0x196C3671u, 0x6E6B06E7u,
    0xFED41B76u, 0x89D32BE0u, 0x10DA7A5Au, 0x67DD4ACCu,
    0xF9B9DF6Fu, 0x8EBEEFF9u, 0x17B7BE43u, 0x60B08ED5u,
    0xD6D6A3E8u, 0xA1D1937Eu, 0x38D8C2C4u, 0x4FDFF252u,
    0xD1BB67F1u, 0xA6BC5767u, 0x3FB506DDu, 0x48B2364Bu,
    0xD80D2BDAu, 0xAF0A1B4Cu, 0x36034AF6u, 0x41047A60u,
    0xDF60EFC3u, 0xA867DF55u, 0x316E8EEFu, 0x4669BE79u,
    0xCB61B38Cu, 0xBC66831Au, 0x256FD2A0u, 0x5268E236u,
    0xCC0C7795u, 0xBB0B4703u, 0x220216B9u, 0x5505262Fu,
    0xC5BA3BBEu, 0xB2BD0B28u, 0x2BB45A92u, 0x5CB36A04u,
    0xC2D7FFA7u, 0xB5D0CF31u, 0x2CD99E8Bu, 0x5BDEAE1Du,
    0x9B64C2B0u, 0xEC63F226u, 0x756AA39Cu, 0x026D930Au,
    0x9C0906A9u, 0xEB0E363Fu, 0x72076785u, 0x05005713u,
    0x95BF4A82u, 0xE2B87A14u, 0x7BB12BAEu, 0x0CB61B38u,
    0x92D28E9Bu, 0xE5D5BE0Du, 0x7CDCEFB7u, 0x0BDBDF21u,
    0x86D3D2D4u, 0xF1D4E242u, 0x68DDB3F8u, 0x1FDA836Eu,
    0x81BE16CDu, 0xF6B9265Bu, 0x6FB077E1u, 0x18B74777u,
    0x88085AE6u, 0xFF0F6A70u, 0x66063BCAu, 0x11010B5Cu,
    0x8F659EFFu, 0xF862AE69u, 0x616BFFD3u, 0x166CCF45u,
    0xA00AE278u, 0xD70DD2EEu, 0x4E048354u, 0x3903B3C2u,
    0xA7672661u, 0xD06016F7u, 0x4969474Du, 0x3E6E77DBu,
    0xAED16A4Au, 0xD9D65ADCu, 0x40DF0B66u, 0x37D83BF0u,
    0xA9BCAE53u, 0xDEBB9EC5u, 0x47B2CF7Fu, 0x30B5FFE9u,
    0xBDBDF21Cu, 0xCABAC28Au, 0x53B39330u, 0x24B4A3A6u,
    0xBAD03605u, 0xCDD70693u, 0x54DE5729u, 0x23D967BFu,
    0xB3667A2Eu, 0xC4614AB8u, 0x5D681B02u, 0x2A6F2B94u,
    0xB40BBE37u, 0xC30C8EA1u, 0x5A05DF1Bu, 0x2D02EF8Du
};
uint32_t CalculateCRC32(const char* data,size_t len)
{
    uint32_t crc=0xffffffff;
    for(size_t i=0;i<len;++i)
    {
        uint8_t byte=static_cast<uint8_t>(static_cast<unsigned char>(data[i]));
        crc=(crc>>8)^(CRCTable[(byte^crc)&0xffu]);
    }
    return crc^0xffffffffu;
}
inline void EncodeFixed32(char* buf, uint32_t val)
{
    buf[0]=(val>>24)&0xff;
    buf[1]=(val>>16)&0xff;
    buf[2]=(val>>8)&0xff;
    buf[3]=(val>>0)&0xff;
}
inline uint32_t DecodeFixed32(const char* buf)
{
    uint32_t t=(static_cast<uint32_t>(static_cast<unsigned char>(buf[0]))<<24)|(static_cast<uint32_t>(static_cast<unsigned char>(buf[1]))<<16)|
    (static_cast<uint32_t>(static_cast<unsigned char>(buf[2]))<<8)|(static_cast<uint32_t>(static_cast<unsigned char>(buf[3]))<<0);
    return t;
}
inline void EncodeFixed64(char* buf, uint64_t val)
{
    for(int i=0;i<8;++i)
    {
        buf[i]=(val>>(7-i)*8)&0xff;
    }
}
inline uint64_t DecodeFixed64(const char* buf)
{
    uint64_t t=0x00000000;
    for(int i=7;i>=0;--i)
    {
        t= t | static_cast<uint64_t>(static_cast<unsigned char>(buf[7-i]))<<8*i;
    }
    return t;
}
enum class ReadStatus { Ok, Eof, Error };
class WAL
{
private:
    std::string path_;
    int         fd_ = -1;
    bool        sync_;

    void CloseFd() {
        if (fd_ >= 0) {
            ::close(fd_);   // 注意：close 之后 fd_ 置 -1，返回值通常忽略
            fd_ = -1;
        }
    }
    void TruncateTo(std::streamoff off) const {
        if (off < 0) return;
        if (::truncate(path_.c_str(), static_cast<off_t>(off)) != 0) {
            std::fprintf(stderr,
                "[WAL][ERROR] truncate failed: path=%s, off=%lld, errno=%d (%s)\n",
                path_.c_str(),
                static_cast<long long>(off),
                errno,
                std::strerror(errno));
        }
    }
    // write 可能短写，必须循环直到写完
    static bool WriteAll(int fd, const char* p, size_t n) {
        while (n > 0) {
            ssize_t w = ::write(fd, p, n);
            if (w < 0) {
                if (errno == EINTR) continue;   // 被信号打断，重试
                return false;
            }
            p += w;
            n -= static_cast<size_t>(w);
        }
        return true;
    }
    // read 可能短读，循环直到读满或 EOF
    static ReadStatus ReadAll(int fd, char* p, size_t n, size_t* out_read)
    {
        size_t total = 0;
        while (total < n) {
            ssize_t r = read(fd, p + total, n - total);
            if (r < 0) {
                if (errno == EINTR) continue;   // 信号打断，重试
                *out_read = total;
                return ReadStatus::Error;       // 真错误
            }
            if (r == 0) {
                *out_read = total;
                return ReadStatus::Eof;         // 正常文件尾
            }
            total += static_cast<size_t>(r);
        }
        *out_read = total;
        return ReadStatus::Ok;                  // 读满
    }
    static bool ReadExact(int fd, char* p, size_t n) {
    size_t got = 0;
    return ReadAll(fd, p, n, &got) == ReadStatus::Ok && got == n;
    }
public:
    explicit WAL(const std::string& path,bool sync = true) : path_(path),sync_(sync)
    {
        fd_ = ::open(path_.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (fd_ < 0) {
            throw std::runtime_error("Failed to open WAL file " + path_ +
                                     ": " + std::strerror(errno));
        }
    }

    ~WAL() { CloseFd(); }

    WAL(const WAL&)            = delete;
    WAL& operator=(const WAL&) = delete;

    void Append(const std::string& key, const std::string& value, uint64_t seq,bool is_delete)
    {
       
        //[type: 1B][klen: 4B][key][vlen: 4B][value][seq: 8B] [crc32: 4B]                     
        constexpr uint32_t kMaxKeyLen   = 64 * 1024;
        constexpr uint32_t kMaxValueLen = 64 * 1024 * 1024;
        if (key.size()   > kMaxKeyLen)   throw std::runtime_error("WAL: key too large");
        if (value.size() > kMaxValueLen) throw std::runtime_error("WAL: value too large");

        uint8_t  type = is_delete ? 1 : 0;
        uint32_t klen = static_cast<uint32_t>(key.size());
        uint32_t vlen = static_cast<uint32_t>(value.size());

        std::vector<char> buf;
        buf.reserve(1 + 4 + klen + 4 + vlen + 4);
        buf.push_back(static_cast<char>(type));

        char tmp[4];
        EncodeFixed32(tmp, klen);
        buf.insert(buf.end(), tmp, tmp + 4);
        buf.insert(buf.end(), key.begin(), key.end());

        EncodeFixed32(tmp, vlen);
        buf.insert(buf.end(), tmp, tmp + 4);
        buf.insert(buf.end(), value.begin(), value.end());

        char tmp8[8];
        EncodeFixed64(tmp8,seq);
        buf.insert(buf.end(), tmp8, tmp8 + 8);

        EncodeFixed32(tmp, CalculateCRC32(buf.data(), buf.size()));
        buf.insert(buf.end(), tmp, tmp + 4);

        // 循环写完
        if (!WriteAll(fd_, buf.data(), buf.size())) {
            throw std::runtime_error("WAL write failed: " + path_ +
                                     ": " + std::strerror(errno));
        }

        // 真正落盘
        if (sync_&&::fdatasync(fd_) != 0) {
            throw std::runtime_error("WAL fdatasync failed: " + path_ +
                                     ": " + std::strerror(errno));
        }
    }

    struct ReplayResult {
        size_t         records_replayed = 0;
        bool           stopped_on_error = false;
        off_t last_good_off    = 0;
    };

    template<typename MemTableType>
    ReplayResult Replay(MemTableType* memtable)
    {
        constexpr uint32_t kMaxKeyLen   = 64 * 1024;
        constexpr uint32_t kMaxValueLen = 64 * 1024 * 1024;

        CloseFd();
        int rfd = ::open(path_.c_str(), O_RDONLY | O_CLOEXEC);
        if (rfd < 0) {
            throw std::runtime_error("Failed to open WAL for replay: " + path_ +
                                     ": " + std::strerror(errno));
        }

        ReplayResult result;
        char header[1];
        char buf4[4];
        char buf8[8];

        // 用 lseek 记录位置
        while (true) {
            // 1. Type
            size_t got = 0;
            ReadStatus st = ReadAll(rfd, header, 1, &got);
            if (st != ReadStatus::Ok) 
            {
                if (st == ReadStatus::Eof && got == 0) break;   // 干净结束
                result.stopped_on_error = true;                  // IO 错误 / 异常截断
                break;
            }
            uint8_t type = static_cast<uint8_t>(header[0]);
            if (type != 0 && type != 1) { result.stopped_on_error = true; break; }

            // 2. KeyLen
            if (!ReadExact(rfd, buf4, 4)) { result.stopped_on_error = true; break; }
            uint32_t klen = DecodeFixed32(buf4);
            if (klen > kMaxKeyLen) { result.stopped_on_error = true; break; }

            // 3. Key
            std::string key(klen, '\0');
            if (klen > 0 && !ReadExact(rfd, &key[0], klen)) {
                result.stopped_on_error = true; break;
            }

            // 4. ValueLen
            if (!ReadExact(rfd, buf4, 4)) { result.stopped_on_error = true; break; }
            uint32_t vlen = DecodeFixed32(buf4);
            if (vlen > kMaxValueLen) { result.stopped_on_error = true; break; }

            // 5. Value
            std::string value(vlen, '\0');
            if (vlen > 0 && !ReadExact(rfd, &value[0], vlen)) {
                result.stopped_on_error = true; break;
            }

            //6.seq
            if(!ReadExact(rfd,buf8,8)){ result.stopped_on_error = true; break; }
            uint64_t seq = DecodeFixed64(buf8);

            // 7. CRC
            if (!ReadExact(rfd, buf4, 4)) { result.stopped_on_error = true; break; }
            uint32_t stored_crc = DecodeFixed32(buf4);

            // 8. 重算 CRC
            std::vector<char> record;
            record.reserve(1 + 4 + klen + 4 + vlen);
            record.push_back(static_cast<char>(type));
            EncodeFixed32(buf4, klen);
            record.insert(record.end(), buf4, buf4 + 4);
            record.insert(record.end(), key.begin(), key.end());
            EncodeFixed32(buf4, vlen);
            record.insert(record.end(), buf4, buf4 + 4);
            record.insert(record.end(), value.begin(), value.end());
            EncodeFixed64(buf8,seq);
            record.insert(record.end(),buf8,buf8+8);

            if (CalculateCRC32(record.data(), record.size()) != stored_crc) {
                result.stopped_on_error = true;
                break;
            }

            // 8. 应用到 MemTable
            if (type == 1) memtable->Delete(key);
            else           memtable->Put(key, value);

            ++result.records_replayed;
            off_t pos = ::lseek(rfd, 0, SEEK_CUR);
            result.last_good_off = static_cast<std::streamoff>(pos);
        }

        ::close(rfd);

        // ---------- 截断损坏尾部 ----------
        if (result.stopped_on_error) {
            if (result.last_good_off > 0) {
                TruncateTo(result.last_good_off);
            } else {
                std::fprintf(stderr,
                    "[WAL][ERROR] first record corrupted, no valid prefix, "
                    "file left untouched: path=%s\n", path_.c_str());
            }
        }

        fd_ = open(path_.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (fd_ < 0) throw std::runtime_error("WAL reopen after replay failed: " + path_);

        return result;
    }
};
/*class WAL
{
private:
    std::string path_;
    std::fstream file_;
    void TruncateTo(std::streamoff off) const
    {
        if (off < 0) return;

        if (::truncate(path_.c_str(), static_cast<off_t>(off)) != 0) {
            std::fprintf(stderr,
                "[WAL][ERROR] truncate failed: path=%s, off=%lld, errno=%d (%s)\n",
                path_.c_str(),
                static_cast<long long>(off),
                errno,
                std::strerror(errno));
        }
    }
public:
    explicit WAL(const std::string& path) : path_(path) 
    {
        // 追加模式打开，二进制
        file_.open(path_, std::ios::binary | std::ios::app);
        if (!file_.is_open()) 
        {
            throw std::runtime_error("Failed to open WAL file "+path_);
        }
    }
    void Append(const std::string& key, const std::string& value, bool is_delete)
    {
        constexpr uint32_t kMaxKeyLen   = 64 * 1024;
        constexpr uint32_t kMaxValueLen = 64 * 1024 * 1024;
        if (key.size()   > kMaxKeyLen)  throw std::runtime_error("WAL: key too large");
        if (value.size() > kMaxValueLen)    throw std::runtime_error("WAL: value too large");
        // 记录格式: [Type: 1byte][KeyLen: 4bytes][Key][ValueLen: 4bytes][Value][CRC32: 4bytes]
        uint8_t type=is_delete?1:0;
        uint32_t klen=key.size();
        uint32_t vlen=value.size();
        std::vector<char> buf;
        buf.reserve(1+4+klen+4+vlen+4);
        buf.push_back(type);

        char tmp[4];
        EncodeFixed32(tmp,klen);
        buf.insert(buf.end(),tmp,tmp+4);
        buf.insert(buf.end(),key.begin(),key.end());    //klen key 

        EncodeFixed32(tmp,vlen);
        buf.insert(buf.end(),tmp,tmp+4);
        buf.insert(buf.end(),value.begin(),value.end());    // vlen value

        EncodeFixed32(tmp,CalculateCRC32(buf.data(),buf.size()));
        buf.insert(buf.end(), tmp, tmp + 4);
        file_.write(buf.data(),buf.size());
        if (file_.fail()) throw std::runtime_error("WAL write failed");
        file_.flush();
        if (file_.fail()) throw std::runtime_error("WAL flush failed");
    }
    
    struct ReplayResult 
    {
        size_t        records_replayed = 0;   // 成功重放的记录数
        bool          stopped_on_error = false; // 是否因损坏/截断提前停止
        std::streamoff last_good_pos   = 0;   // 最后一个完整记录的末尾偏移
    };
    template<typename MemTabletype>
    ReplayResult Replay(MemTabletype* memtable)
    {
        constexpr uint32_t kMaxKeyLen   = 64 * 1024;        // 64KB
        constexpr uint32_t kMaxValueLen = 64 * 1024 * 1024; // 64MB

        file_.close();
        file_.clear();
        file_.open(path_, std::ios::binary | std::ios::in);
        if (!file_.is_open())
        throw std::runtime_error("Failed to open WAL for replay: " + path_);
        ReplayResult result;
        char header[1];
        char buf4[4];

        while(true)
        {
            std::streampos=file_.tellg();
            //1.type
            if(!file_.read(header,1))
            {
                if(file_.gcount()==0)break; //EOF normally break
                result.stopped_on_error=true;
                break;
            }
            uint8_t type=static_cast<uint8_t>(header[0]);
            if(type!=0&&type!=1){result.stopped_on_error=true;   break;}

            //2.klen
            if(!file_.read(buf4,4)){result.stopped_on_error=true;   break;}
            uint32_t klen=DecodeFixed32(buf4);
            if(klen>kMaxKeyLen){result.stopped_on_error=true;   break;}

            //3.key
            std::string key(klen,'\0');
            if(klen>0&&!file_.read(key.data(),klen)){result.stopped_on_error=true;   break;}

            //4vlen
            if(!file_.read(buf4,4)){result.stopped_on_error=true;   break;}
            uint32_t vlen=DecodeFixed32(buf4);
            if(vlen>kMaxValueLen){result.stopped_on_error=true;   break;}

            //5.value
            std::string value(vlen,'\0');
            if(vlen>0&&!file_.read(value.data(),vlen)){result.stopped_on_error=true;   break;}

            //6.CRC
            if(!file_.read(buf4,4)){result.stopped_on_error=true;   break;}
            uint32_t stored_crc=DecodeFixed32(buf4);

            //重新构建算CRC的数据
            std::vector<char> record;
            record.reserve(1 + 4 + klen + 4 + vlen);
            record.push_back(static_cast<char>(type));
            EncodeFixed32(buf4, klen);
            record.insert(record.end(), buf4, buf4 + 4);
            record.insert(record.end(), key.begin(), key.end());
            EncodeFixed32(buf4, vlen);
            record.insert(record.end(), buf4, buf4 + 4);
            record.insert(record.end(), value.begin(), value.end());

            uint32_t calc_crc=CalculateCRC32(record.data(),record.size());
            if (calc_crc != stored_crc) 
            {
            result.stopped_on_error = true;     // 内容损坏
            break;
            }

            // 应用到 MemTable
            if (type == 1) memtable->Delete(key);
            else memtable->Put(key, value);
        
            ++result.records_replayed;
            result.last_good_pos =const_cast<std::streamoff>(file_.tellg());    // 这条记录完整读完的末尾(下一条记录的起始位置)
        }

        file_.close();
        file_.clear();
        if (result.stopped_on_error) 
        {
            if (result.last_good_off > 0) {
                // 正常情况：截到最后一个完整记录末尾
                TruncateTo(result.last_good_off);
            } else {
                // 第一条记录就损坏，没有任何有效前缀
                // 策略 A：不碰文件，报错让上层处理（当前选择）
                std::fprintf(stderr,
                    "[WAL][ERROR] first record corrupted, no valid prefix, "
                    "file left untouched: path=%s\n",
                    path_.c_str());
                // 策略 B：如果确认整个文件都不可信，可以清空：
                // TruncateTo(0);
            }
        }
        return result;
    }
};*/