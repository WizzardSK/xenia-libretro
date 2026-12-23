/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_VFS_DISC_SOURCE_H_
#define XENIA_VFS_DISC_SOURCE_H_

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include "xenia/base/mapped_memory.h"
#include "xenia/vfs/gdfx_util.h"

namespace xe {
namespace vfs {

// A disc image's bytes: the image mapped, as always, or, where it cannot be
// mapped (a frontend path such as a libretro core's saf:// one, which only
// xe::filesystem::OpenFile can open), read from the file.
class DiscSource {
 public:
  static std::unique_ptr<DiscSource> Open(const std::filesystem::path& path);
  virtual ~DiscSource() = default;

  virtual size_t size() const = 0;
  // All of [offset, offset + length), or false.
  virtual bool Read(size_t offset, void* buffer, size_t length) = 0;
  // The mapping, nullptr when the image is read from a file.
  virtual MappedMemory* mmap() { return nullptr; }
};

// GdfxFindPartition, reading only the sector each likely offset names.
std::optional<GdfxPartitionInfo> GdfxFindPartition(DiscSource& source);

// The XEX at the root of the image's game partition (default.xex), read
// whole: what ExtractIsoMetadata reads of a mapped image.
std::optional<std::vector<uint8_t>> GdfxReadRootFile(DiscSource& source,
                                                     const char* filename);

}  // namespace vfs
}  // namespace xe

#endif  // XENIA_VFS_DISC_SOURCE_H_
