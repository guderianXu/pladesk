#pragma once

#include "agent/AgentInputProtocol.h"

#include <memory>

namespace remote::agent {

class AgentWaylandPortal;

// Persistent libei sender for one Portal RemoteDesktop session. The D-Bus
// compatibility path remains in AgentWaylandPortal, while all hot-path EIS
// device/seat state lives here.
class AgentWaylandEisInput final {
  public:
    explicit AgentWaylandEisInput(AgentWaylandPortal *owner);
    ~AgentWaylandEisInput();

    AgentWaylandEisInput(const AgentWaylandEisInput &) = delete;
    AgentWaylandEisInput &operator=(const AgentWaylandEisInput &) = delete;

    [[nodiscard]] bool start(int fd, QString *error);
    void stop();
    [[nodiscard]] bool inject(const AgentInputMessage &message, uint streamNodeId,
                              QString *error);

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace remote::agent
