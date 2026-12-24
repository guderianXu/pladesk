#include "rdp/RdpInputFocus.h"

namespace remote {

bool restoreRdpInputFocusWith(rdpInput *input, const UINT16 toggleStates,
                              const RdpFocusInSender sender) noexcept
{
    if (!input || !sender)
        return false;
    return sender(input, toggleStates) != FALSE;
}

bool restoreRdpInputFocus(rdpInput *input, const UINT16 toggleStates) noexcept
{
    return restoreRdpInputFocusWith(input, toggleStates,
                                    &freerdp_input_send_focus_in_event);
}

} // namespace remote
