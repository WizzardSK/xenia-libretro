/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/apu/host_media_session.h"

#include "xenia/base/platform.h"

namespace xe {
namespace apu {

// libretro: also on Windows without the C++/WinRT headers (the buildbot's
// cross toolchain), see host_media_session_win.cc
#if !XE_PLATFORM_WIN32 || !__has_include(<winrt/Windows.Foundation.h>)
std::unique_ptr<HostMediaSession> HostMediaSession::Create() { return nullptr; }
#endif

}  // namespace apu
}  // namespace xe
