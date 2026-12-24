#pragma once

#include <QImage>
#include <QSize>

#include <cstdint>
#include <memory>

namespace remote::agent {

class AgentWaylandPortal;

// Owns the PipeWire thread, format negotiation and the latest CPU fallback
// frame. Keeping this independent from Portal D-Bus orchestration makes the
// future DMA-BUF/GPU-surface path replaceable without growing the session
// state machine.
class AgentWaylandPipeWireCapture final {
  public:
    explicit AgentWaylandPipeWireCapture(AgentWaylandPortal *owner);
    ~AgentWaylandPipeWireCapture();

    AgentWaylandPipeWireCapture(const AgentWaylandPipeWireCapture &) = delete;
    AgentWaylandPipeWireCapture &operator=(const AgentWaylandPipeWireCapture &) = delete;

    [[nodiscard]] bool start(int fd, uint nodeId, QSize preferredSize, int maxFps,
                             QString *error);
    void stop();
    [[nodiscard]] QImage latest(std::uint64_t *generation = nullptr) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace remote::agent
