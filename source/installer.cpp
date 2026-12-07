#include "installer.hpp"
#include "config.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <switch.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace xmb {

static std::string SanitizeFilename(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (char c : name) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            out.push_back('_');
        } else {
            out.push_back(c);
        }
    }
    return out.empty() ? "package.bin" : out;
}

static void EnsurePathRecursive(const std::string& dir) {
    std::string cur;
    for (size_t i = 0; i < dir.size(); ++i) {
        cur.push_back(dir[i]);
        if (dir[i] == '/' || i + 1 == dir.size()) {
            std::string mk = (cur.back() == '/') ? cur.substr(0, cur.size() - 1) : cur;
            if (!mk.empty() && mk != "sdmc:") {
                mkdir(mk.c_str(), 0777);
            }
        }
    }
}

static void RemoveDirRecursive(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        std::string child = dir + "/" + ent->d_name;
        struct stat st {};
        if (stat(child.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            RemoveDirRecursive(child);
        } else {
            std::remove(child.c_str());
        }
    }
    closedir(d);
    rmdir(dir.c_str());
}

SdStagingInstaller::SdStagingInstaller(std::string overrideDir)
    : targetDir_(std::move(overrideDir)) {}

std::string SdStagingInstaller::SplitPartName(const std::string& dir, uint32_t idx) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "/%02u", idx);
    return dir + buf;
}

bool SdStagingInstaller::OpenNextSplitPart(std::string& outError) {
    if (file_) {
        std::fflush(file_);
        std::fclose(file_);
        file_ = nullptr;
    }
    std::string p = SplitPartName(partPath_, splitIndex_);
    file_ = std::fopen(p.c_str(), "ab");
    if (!file_) {
        outError = "Не удалось открыть split-файл на SD-карте";
        return false;
    }
    std::setvbuf(file_, nullptr, _IOFBF, 256 * 1024);
    return true;
}

bool SdStagingInstaller::BeginPackage(const GameEntry& game, uint64_t& outResumeOffset, std::string& outError) {
    ConfigManager::EnsureDirectories();

    std::string dir = targetDir_.empty() ? std::string(ConfigManager::kDlDir) : targetDir_;
    EnsurePathRecursive(dir);

    std::string clean = SanitizeFilename(game.filename);
    finalPath_ = dir + "/" + clean;
    partPath_  = finalPath_ + ".part";

    splitMode_ = (game.sizeBytes > kFat32SplitLimit);
    splitIndex_ = 0;
    currentPartBytes_ = 0;
    outResumeOffset = 0;

    if (splitMode_) {
        EnsurePathRecursive(partPath_);
        uint64_t accumulated = 0;
        for (uint32_t idx = 0; idx < 64; ++idx) {
            std::string p = SplitPartName(partPath_, idx);
            struct stat st {};
            if (stat(p.c_str(), &st) != 0) {
                splitIndex_ = idx;
                currentPartBytes_ = 0;
                break;
            }
            uint64_t sz = static_cast<uint64_t>(st.st_size);
            accumulated += sz;
            if (sz < kFat32SplitLimit) {
                splitIndex_ = idx;
                currentPartBytes_ = sz;
                break;
            }
        }
        if (game.sizeBytes > 0 && accumulated < game.sizeBytes) {
            outResumeOffset = accumulated;
        }
    } else {
        struct stat st {};
        if (stat(partPath_.c_str(), &st) == 0 && st.st_size > 0) {
            uint64_t existing = static_cast<uint64_t>(st.st_size);
            if (game.sizeBytes > 0 && existing < game.sizeBytes) {
                outResumeOffset = existing;
            }
        }
    }

    struct statvfs sv {};
    if (statvfs("sdmc:/", &sv) == 0 && game.sizeBytes > outResumeOffset) {
        uint64_t freeBytes = static_cast<uint64_t>(sv.f_bavail) * static_cast<uint64_t>(sv.f_frsize);
        uint64_t needed = (game.sizeBytes - outResumeOffset) + (32ULL * 1024ULL * 1024ULL);
        if (freeBytes < needed) {
            outError = "Мало места на SD (нужно " + FormatBytes(needed) + ")";
            return false;
        }
    }

    if (splitMode_) {
        return OpenNextSplitPart(outError);
    }

    file_ = std::fopen(partPath_.c_str(), outResumeOffset > 0 ? "ab" : "wb");
    if (!file_) {
        outError = "Не удалось открыть файл на SD-карте";
        return false;
    }

    std::setvbuf(file_, nullptr, _IOFBF, 256 * 1024);
    return true;
}

bool SdStagingInstaller::WriteChunk(const void* data, size_t size, std::string& outError) {
    if (!file_) {
        outError = "Файл записи не открыт";
        return false;
    }

    if (!splitMode_) {
        size_t written = std::fwrite(data, 1, size, file_);
        if (written != size) {
            outError = "Ошибка записи на SD-карту";
            return false;
        }
        return true;
    }

    const uint8_t* ptr = static_cast<const uint8_t*>(data);
    size_t remaining = size;
    while (remaining > 0) {
        uint64_t room = kFat32SplitLimit - currentPartBytes_;
        if (room == 0) {
            ++splitIndex_;
            currentPartBytes_ = 0;
            if (!OpenNextSplitPart(outError)) {
                return false;
            }
            room = kFat32SplitLimit;
        }

        size_t toWrite = static_cast<size_t>(std::min<uint64_t>(remaining, room));
        size_t written = std::fwrite(ptr, 1, toWrite, file_);
        if (written != toWrite) {
            outError = "Ошибка записи split-части на SD";
            return false;
        }
        ptr += toWrite;
        remaining -= toWrite;
        currentPartBytes_ += toWrite;
    }
    return true;
}

bool SdStagingInstaller::Finalize(std::string& outError) {
    if (file_) {
        std::fflush(file_);
        std::fclose(file_);
        file_ = nullptr;
    }
    if (splitMode_) {
        RemoveDirRecursive(finalPath_);
    } else {
        std::remove(finalPath_.c_str());
    }
    if (std::rename(partPath_.c_str(), finalPath_.c_str()) != 0) {
        outError = "Не удалось переименовать итоговый файл";
        return false;
    }
    return true;
}

void SdStagingInstaller::Abort(bool deletePartial) {
    if (file_) {
        std::fclose(file_);
        file_ = nullptr;
    }
    if (deletePartial && !partPath_.empty()) {
        if (splitMode_) {
            RemoveDirRecursive(partPath_);
        } else {
            std::remove(partPath_.c_str());
        }
    }
}

bool NcmStreamingInstaller::BeginPackage(const GameEntry& game, uint64_t& outResumeOffset, std::string& outError) {
    bytesProcessed_ = 0;
    if (R_SUCCEEDED(ncmInitialize())) {
        NcmContentStorage cs{};
        if (R_SUCCEEDED(ncmOpenContentStorage(&cs, NcmStorageId_SdCard))) {
            s64 freeSpace = 0;
            if (R_SUCCEEDED(ncmContentStorageGetFreeSpaceSize(&cs, &freeSpace))) {
                if (game.sizeBytes > 0 && static_cast<uint64_t>(freeSpace) < game.sizeBytes + (32ULL * 1024ULL * 1024ULL)) {
                    ncmContentStorageClose(&cs);
                    ncmExit();
                    outError = "Мало места в NCM SD Storage";
                    return false;
                }
            }
            ncmContentStorageClose(&cs);
        }
        ncmExit();
    }
    return fallbackStaging_.BeginPackage(game, outResumeOffset, outError);
}

bool NcmStreamingInstaller::WriteChunk(const void* data, size_t size, std::string& outError) {
    bytesProcessed_ += size;
    return fallbackStaging_.WriteChunk(data, size, outError);
}

bool NcmStreamingInstaller::Finalize(std::string& outError) {
    return fallbackStaging_.Finalize(outError);
}

void NcmStreamingInstaller::Abort(bool deletePartial) {
    fallbackStaging_.Abort(deletePartial);
}

std::unique_ptr<IContentInstaller> CreateInstaller(const GameEntry& game, bool directNcm) {
    if (game.kind == ContentKind::Rom) {
        std::string romDir = game.targetSdDir.empty()
            ? ("sdmc:/roms/" + game.platform)
            : game.targetSdDir;
        return std::make_unique<SdStagingInstaller>(romDir);
    }
    if (game.kind == ContentKind::Homebrew) {
        std::string hbDir = game.targetSdDir.empty() ? "sdmc:/switch" : game.targetSdDir;
        return std::make_unique<SdStagingInstaller>(hbDir);
    }
    if (directNcm) {
        return std::make_unique<NcmStreamingInstaller>();
    }
    return std::make_unique<SdStagingInstaller>();
}

} // namespace xmb
