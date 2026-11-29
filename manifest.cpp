#include "manifest.h"
#include "WAL.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <cerrno>
#include <cstring>
#include <cstdio>
static constexpr uint64_t kManifestMagic = 0x4D414E4946455354ULL; // "MANIFEST"
static constexpr const char* kManifestFile = "MANIFEST";
static constexpr const char* kManifestTmp  = "MANIFEST.tmp";
// 最小长度：magic(8) + log_number(8) + count(4) + crc(4)
static constexpr size_t kMinManifestSize = 24;

static bool WriteAllFd(int fd, const char* p, size_t n) 
{
    while (n > 0) 
    {
        ssize_t w = ::write(fd, p, n);
        if (w < 0) 
        {
            if (errno == EINTR) continue;
            return false;
        }
        p += w;
        n -= static_cast<size_t>(w);
    }
    return true;
}

bool FsyncDir(const std::string &dir, std::string *err)
{
    int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) 
    {
        if (err) *err = "open dir failed: " + std::string(std::strerror(errno));
        return false;
    }
    bool ok = (::fsync(fd) == 0);
    if (!ok && err) *err = "fsync dir failed: " + std::string(std::strerror(errno));
    ::close(fd);
    return ok;
}

bool WriteManifest(const std::string &dir, const ManifestState &state, std::string *err)
{
    // 序列化：[magic 8B][log_number 8B][count 4B][sst_num 8B]*count[CRC 4B]
    std::string buf;
    buf.resize(8 + 8 + 4 + state.valid_sstables.size() * 8 + 4);
    char* p = &buf[0];

    EncodeFixed64(p,kManifestMagic);    p+=8;
    EncodeFixed64(p,state.log_number);  p+=8;
    EncodeFixed32(p, static_cast<uint32_t>(state.valid_sstables.size())); p += 4;
    for(uint64_t n: state.valid_sstables)
    {
        EncodeFixed64(p, n);    p += 8;
    }

    EncodeFixed32(p, CalculateCRC32(buf.data(), buf.size() - 4));
    //先写tmp
    std::string tmp_path=dir+"/"+kManifestTmp;
    int fd =open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if(fd<0)
    {
        if (err) *err = "open manifest.tmp failed: " + std::string(std::strerror(errno));
        return false;
    }
    bool ok=WriteAllFd(fd,buf.data(),buf.size());
    if(ok&& fsync(fd)!=0)
    {
        ok = false;
        if (err) *err = "fsync manifest.tmp failed: " + std::string(std::strerror(errno));
    }
    close(fd);
    if(!ok)
    {
        unlink(tmp_path.c_str()); 
        return false;
    }

    //原子rename
    std::string final_path = dir + "/" + kManifestFile;
    if (rename(tmp_path.c_str(), final_path.c_str()) != 0) 
    {
        if (err) *err = "rename manifest failed: " + std::string(std::strerror(errno));
        unlink(tmp_path.c_str());
        return false;
    } 

    //fsync目录，确保rename持久化
    return FsyncDir(dir,err);
}

bool ReadManifest(const std::string &dir, ManifestState *state, bool *exists, std::string *err)
{
    if (exists) *exists = false;
    std::string path = dir + "/" + kManifestFile;
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if(fd<0)
    {
        if(errno==ENOENT) return true;  //新的DB
        if (err) *err = "open manifest failed: " + std::string(std::strerror(errno));
        return false;
    }
    struct stat st{};
    if(fstat(fd, &st) != 0 || static_cast<size_t>(st.st_size) < kMinManifestSize)   //文件状态没读到或者文件大小小于最短dax
    {
        if (err) *err = "manifest stat failed or too small";
        close(fd);
        return false;
    }
    std::string buf;
    buf.resize(static_cast<size_t>(st.st_size));
    size_t total=0;
    while(total<buf.size())
    {
        ssize_t r=read(fd,&buf[total],buf.size()-total);
        if(r<0)
        {
            if (errno == EINTR) continue;
            if (err) *err = "read manifest failed: " + std::string(std::strerror(errno));
            close(fd);
            return false;
        }
        if(r==0)break;
        total+=static_cast<size_t>(r);
    }
    close(fd);
    if (total != buf.size()) 
    {
        if (err) *err = "short read manifest";
        return false;
    }

    //[magic 8B][log_number 8B][count 4B][sst_num 8B]*count[CRC 4B]
    const char* p=buf.data();
    uint64_t magic = DecodeFixed64(p);      p+=8;
    if(magic!=kManifestMagic)
    {
        if(err)*err="bad manifest magic";
        return false;
    } 
    uint64_t log_number=DecodeFixed64(p);   p+=8;
    uint32_t count=DecodeFixed32(p);        p+=4;
    size_t expect=8+8+4+static_cast<size_t>(count)*8+4;
    if (buf.size() != expect) 
    {
        if (err) *err = "manifest size mismatch";
        return false;
    }
    std::vector<uint64_t> valid;
    valid.reserve(count);
    for (uint32_t i = 0; i < count; ++i) 
    {
        uint64_t n = DecodeFixed64(p);      p+=8;
        valid.push_back(n);
    }
    uint32_t stored_crc = DecodeFixed32(p);
    uint32_t calc = CalculateCRC32(buf.data(), buf.size() - 4);
    if (stored_crc != calc) 
    {
        if (err) *err = "manifest crc mismatch";
        return false;
    }
    state->log_number=log_number;
    state->valid_sstables=std::move(valid);
    if (exists) *exists = true;
    return true;
}
