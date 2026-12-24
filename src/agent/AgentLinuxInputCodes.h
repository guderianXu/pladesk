#pragma once

#include "agent/AgentInputProtocol.h"

namespace remote::agent {

[[nodiscard]] uint agentLinuxKeyCode(std::uint16_t usage) noexcept;
[[nodiscard]] uint agentLinuxButtonCode(AgentPointerButton button) noexcept;

} // namespace remote::agent
