/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/disc_source.h"

#include <cstdio>
#include <cstring>
#include <mutex>

#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"

namespace xe {
namespace vfs {

namespace {

class MappedDiscSource : public DiscSource {
 public:
  explicit MappedDiscSource(std::unique_ptr<MappedMemory> mmap)
      : mmap_(std::move(mmap)) {}

  size_t size() const override { return mmap_->size(); }
  bool Read(size_t offset, void* buffer, size_t length) override {
    if (offset > mmap_->size() || length > mmap_->size() - offset) {
      return false;
    }
    std::memcpy(buffer, mmap_->data() + offset, length);
    return true;
  }
  MappedMemory* mmap() override { return mmap_.get(); }

 private:
  std::unique_ptr<MappedMemory> mmap_;
};

// One stream, so a read seeks and reads under the lock: the device says it
// takes concurrent I/O.
class FileDiscSource : public DiscSource {
 public:
  FileDiscSource(FILE* file, size_t size) : file_(file), size_(size) {}
  ~FileDiscSource() override { fclose(file_); }

  size_t size() const override { return size_; }
  bool Read(size_t offset, void* buffer, size_t length) override {
    if (offset > size_ || length > size_ - offset) {
      return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!xe::filesystem::Seek(file_, int64_t(offset), SEEK_SET)) {
      return false;
    }
    return fread(buffer, 1, length, file_) == length;
  }

 private:
  FILE* file_;
  size_t size_;
  std::mutex mutex_;
};

}  // namespace

std::unique_ptr<DiscSource> DiscSource::Open(
    const std::filesystem::path& path) {
  if (auto mmap = MappedMemory::Open(path, MappedMemory::Mode::kRead)) {
    return std::make_unique<MappedDiscSource>(std::move(mmap));
  }
  FILE* file = xe::filesystem::OpenFile(path, "rb");
  if (!file) {
    return nullptr;
  }
  int64_t size = -1;
  if (xe::filesystem::Seek(file, 0, SEEK_END)) {
    size = xe::filesystem::Tell(file);
  }
  if (size <= 0) {
    fclose(file);
    return nullptr;
  }
  XELOGI("Disc image read from its file, it cannot be mapped");
  return std::make_unique<FileDiscSource>(file, size_t(size));
}

std::optional<GdfxPartitionInfo> GdfxFindPartition(DiscSource& source) {
  for (size_t offset : kGdfxLikelyOffsets) {
    // Magic is at sector 32 of the game partition, then the root's place.
    const size_t sector32_offset = offset + (32 * kGdfxSectorSize);
    uint8_t header[36];
    if (!source.Read(sector32_offset, header, sizeof(header)) ||
        !GdfxVerifyMagic(header, sizeof(header), 0)) {
      continue;
    }
    uint32_t root_sector = xe::load<uint32_t>(header + 20);
    uint32_t root_size = xe::load<uint32_t>(header + 24);
    uint64_t creation_time = xe::load<uint64_t>(header + 28);
    if (root_size < 13 || root_size > 32 * 1024 * 1024) {
      continue;
    }
    return GdfxPartitionInfo{offset, root_sector, root_size, creation_time};
  }
  return std::nullopt;
}

std::optional<GdfxFileLocation> GdfxFindRootFile(DiscSource& source,
                                                 const char* filename) {
  auto partition = GdfxFindPartition(source);
  if (!partition) {
    return std::nullopt;
  }
  std::vector<uint8_t> root(partition->root_size);
  if (!source.Read(partition->game_offset +
                       size_t(partition->root_sector) * kGdfxSectorSize,
                   root.data(), root.size())) {
    return std::nullopt;
  }
  auto location = detail::GdfxFindFileInDirectory(
      nullptr, 0, partition->game_offset, root.data(), root.size(), 0,
      filename, std::strlen(filename), 0);
  if (!location || location->offset > source.size() ||
      source.size() - location->offset < location->length) {
    return std::nullopt;
  }
  return location;
}

std::optional<GdfxFileLocation> FindXboxOriginalXbe(DiscSource& source) {
  if (GdfxFindRootFile(source, "default.xex")) {
    return std::nullopt;
  }
  return GdfxFindRootFile(source, "default.xbe");
}

std::optional<std::vector<uint8_t>> GdfxReadRootFile(DiscSource& source,
                                                     const char* filename) {
  auto location = GdfxFindRootFile(source, filename);
  if (!location) {
    return std::nullopt;
  }
  std::vector<uint8_t> file(location->length);
  if (!source.Read(location->offset, file.data(), file.size())) {
    return std::nullopt;
  }
  return file;
}

}  // namespace vfs
}  // namespace xe
