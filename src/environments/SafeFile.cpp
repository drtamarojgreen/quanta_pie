#include "SafeFile.h"
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace SafeFile {

namespace {

bool syncPath(const std::string& path) {
#ifdef _WIN32
    int file = _open(path.c_str(), _O_RDWR);
    if (file < 0) {
        return false;
    }
    bool synced = _commit(file) == 0;
    _close(file);
    return synced;
#else
    int file = open(path.c_str(), O_RDONLY);
    if (file < 0) {
        return false;
    }
    bool synced = fsync(file) == 0;
    close(file);
    return synced;
#endif
}

} // namespace

bool sync(const std::string& path) {
    return syncPath(path);
}

bool write(const std::string& path, const std::string& contents, bool owner_only) {
    namespace fs = std::filesystem;
    std::string temporary = path + ".tmp";
    std::error_code problem;
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << contents;
        out.close();
        if (!out) {
            fs::remove(temporary, problem);
            return false;
        }
    }
    if (owner_only) {
        fs::permissions(temporary, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, problem);
    }
    if (!syncPath(temporary)) {
        fs::remove(temporary, problem);
        return false;
    }
    fs::rename(temporary, path, problem);
    if (problem) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        return false;
    }
#ifndef _WIN32
    // The swap itself only survives a power cut once its folder has reached the disk.
    fs::path parent = fs::path(path).parent_path();
    syncPath(parent.empty() ? "." : parent.string());
#endif
    return true;
}

} // namespace SafeFile
