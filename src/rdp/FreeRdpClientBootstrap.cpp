#include "rdp/FreeRdpClientBootstrap.h"

extern "C" {
#include <freerdp/addin.h>
#include <freerdp/client/channels.h>
#include <freerdp/channels/channels.h>
}

#include <mutex>

namespace remote {

bool initializeFreeRdpClientChannels() noexcept
{
#if defined(WITH_CHANNELS)
    static std::once_flag registrationFlag;
    static bool registrationSucceeded = false;
    std::call_once(registrationFlag, [] {
        registrationSucceeded =
            freerdp_register_addin_provider(freerdp_channels_load_static_addin_entry, 0)
            == CHANNEL_RC_OK;
    });
    return registrationSucceeded;
#else
    return false;
#endif
}

} // namespace remote
