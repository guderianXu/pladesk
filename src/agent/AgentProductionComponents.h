#pragma once

#include <memory>

namespace remote::agent {

class AgentRemoteRuntimeComponents;

[[nodiscard]] std::unique_ptr<AgentRemoteRuntimeComponents>
createAgentProductionComponents();

} // namespace remote::agent
