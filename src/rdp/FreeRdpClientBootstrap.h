#pragma once

namespace remote {

// Registers the statically linked FreeRDP client channel provider used by
// freerdp_client_load_addins(). The registration is process-global, so this
// function is safe to call before every connection attempt.
[[nodiscard]] bool initializeFreeRdpClientChannels() noexcept;

} // namespace remote
