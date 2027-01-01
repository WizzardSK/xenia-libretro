/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/devices/disc_image_device.h"

#include "xenia/base/literals.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/vfs/devices/disc_image_entry.h"
#include "xenia/vfs/gdfx_util.h"

namespace xe {
namespace vfs {

using namespace xe::literals;

DiscImageDevice::DiscImageDevice(const std::string_view mount_path,
                                 const std::filesystem::path& host_path)
    : Device(mount_path), name_("GDFX"), host_path_(host_path) {}

DiscImageDevice::~DiscImageDevice() = default;

bool DiscImageDevice::Initialize() {
  source_ = DiscSource::Open(host_path_);
  if (!source_) {
    XELOGE("Disc image could not be opened");
    return false;
  } else {
    XELOGFS("DiscImageDevice::Initialize");
  }

  ParseState state = {0};
  state.size = source_->size();
  auto result = Verify(&state);
  if (result != Error::kSuccess) {
    XELOGE("Failed to verify disc image header: {}",
           static_cast<int32_t>(result));
    return false;
  }

  result = ReadAllEntries(&state);
  if (result != Error::kSuccess) {
    XELOGE("Failed to read all GDFX entries: {}", static_cast<int32_t>(result));
    return false;
  }

  return true;
}

void DiscImageDevice::Dump(StringBuffer* string_buffer) {
  auto global_lock = global_critical_region_.Acquire();
  root_entry_->Dump(string_buffer, 0);
}

Entry* DiscImageDevice::ResolvePath(const std::string_view path) {
  // The filesystem will have stripped our prefix off already, so the path will
  // be in the form:
  // some\PATH.foo
  XELOGFS("DiscImageDevice::ResolvePath({})", path);
  return root_entry_->ResolvePath(path);
}

DiscImageDevice::Error DiscImageDevice::Verify(ParseState* state) {
  // Use shared GDFX utility to find the game partition.
  auto partition = GdfxFindPartition(*source_);
  if (!partition) {
    return Error::kErrorFileMismatch;
  }

  state->game_offset = partition->game_offset;
  state->root_sector = partition->root_sector;
  state->root_size = partition->root_size;
  state->creation_time = partition->creation_time;
  state->root_offset =
      state->game_offset + (state->root_sector * kGdfxSectorSize);

  return Error::kSuccess;
}

DiscImageDevice::Error DiscImageDevice::ReadAllEntries(ParseState* state) {
  std::vector<uint8_t> root_buffer(state->root_size);
  if (!source_->Read(state->root_offset, root_buffer.data(),
                     root_buffer.size())) {
    return Error::kErrorReadError;
  }
  auto root_entry = new DiscImageEntry(this, nullptr, "", source_.get());
  root_entry->attributes_ = kFileAttributeDirectory;
  root_entry->create_timestamp_ = state->creation_time;
  root_entry->access_timestamp_ = state->creation_time;
  root_entry->write_timestamp_ = state->creation_time;
  root_entry_ = std::unique_ptr<Entry>(root_entry);

  if (!ReadEntry(state, root_buffer.data(), root_buffer.size(), 0,
                 root_entry)) {
    return Error::kErrorOutOfMemory;
  }

  return Error::kSuccess;
}

bool DiscImageDevice::ReadEntry(ParseState* state, const uint8_t* buffer,
                                size_t buffer_size, uint32_t entry_ordinal,
                                DiscImageEntry* parent) {
  // An entry past the directory's end: none (a mapped image read on into
  // whatever followed it).
  const size_t entry_offset = size_t(entry_ordinal) * 4;
  if (entry_offset + 14 > buffer_size ||
      entry_offset + 14 + buffer[entry_offset + 13] > buffer_size) {
    return true;
  }
  const uint8_t* p = buffer + entry_offset;

  uint16_t node_l = xe::load<uint16_t>(p + 0);
  uint16_t node_r = xe::load<uint16_t>(p + 2);
  size_t sector = xe::load<uint32_t>(p + 4);
  size_t length = xe::load<uint32_t>(p + 8);
  uint8_t attributes = xe::load<uint8_t>(p + 12);
  uint8_t name_length = xe::load<uint8_t>(p + 13);
  auto name_buffer = reinterpret_cast<const char*>(p + 14);

  if (node_l == kGdfxPaddingOffset) {
    const uint32_t padded_ordinal = GdfxPaddedEntryOrdinal(entry_ordinal);
    return !padded_ordinal ||
           ReadEntry(state, buffer, buffer_size, padded_ordinal, parent);
  }

  if (node_l && !ReadEntry(state, buffer, buffer_size, node_l, parent)) {
    return false;
  }

  // Filename is stored as Windows-1252, convert it to UTF-8.
  auto ansi_name = std::string(name_buffer, name_length);
  auto name = xe::win1252_to_utf8(ansi_name);

  auto entry = DiscImageEntry::Create(this, parent, name, source_.get());
  entry->attributes_ = attributes | kFileAttributeReadOnly;
  entry->size_ = length;
  entry->allocation_size_ = xe::round_up(length, bytes_per_sector());

  // The volume's time, as on a console. Games check cached copies against it.
  entry->create_timestamp_ = state->creation_time;
  entry->access_timestamp_ = state->creation_time;
  entry->write_timestamp_ = state->creation_time;

  if (attributes & kFileAttributeDirectory) {
    // Folder.
    entry->data_offset_ = 0;
    entry->data_size_ = 0;
    if (length) {
      // Not a leaf - read in children.
      if (state->size < state->game_offset + (sector * kGdfxSectorSize)) {
        // Out of bounds read.
        return false;
      }
      // Read child list.
      std::vector<uint8_t> folder(length);
      if (!source_->Read(state->game_offset + (sector * kGdfxSectorSize),
                         folder.data(), folder.size())) {
        return false;
      }
      if (!ReadEntry(state, folder.data(), folder.size(), 0, entry.get())) {
        return false;
      }
    }
  } else {
    // File.
    entry->data_offset_ = state->game_offset + (sector * kGdfxSectorSize);
    entry->data_size_ = length;
  }

  // Add to parent.
  parent->children_.emplace_back(std::move(entry));

  // Read next file in the list.
  if (node_r && !ReadEntry(state, buffer, buffer_size, node_r, parent)) {
    return false;
  }

  return true;
}

}  // namespace vfs
}  // namespace xe
