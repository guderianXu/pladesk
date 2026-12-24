#pragma once

extern "C" {
#include <freerdp/settings_types.h>
}

namespace remote {

// File clipboard requires a separate FreeRDP permission bit from ordinary
// text/image clipboard. Remote-to-local file transfer is not implemented yet.
inline constexpr UINT32 rdpClipboardFeatureMask =
    CLIPRDR_FLAG_LOCAL_TO_REMOTE | CLIPRDR_FLAG_LOCAL_TO_REMOTE_FILES |
    CLIPRDR_FLAG_REMOTE_TO_LOCAL;

} // namespace remote
