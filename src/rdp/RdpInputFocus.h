#pragma once

extern "C" {
#include <freerdp/input.h>
}

namespace remote {

using RdpFocusInSender = BOOL (*)(rdpInput *input, UINT16 toggleStates);

// Re-establishes the server-side input focus after a fresh connection or an
// automatic reconnect. The injectable sender keeps the protocol decision
// independently testable without opening an RDP connection.
[[nodiscard]] bool restoreRdpInputFocus(rdpInput *input,
                                        UINT16 toggleStates = 0) noexcept;
[[nodiscard]] bool restoreRdpInputFocusWith(rdpInput *input,
                                            UINT16 toggleStates,
                                            RdpFocusInSender sender) noexcept;

} // namespace remote
