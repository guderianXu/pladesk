#pragma once

#include "AgentGamepadProtocol.h"

#include <QString>

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace remote::agent {

struct AgentGamepadBackendInfo {
    bool available = false;
    QString name;
    QString error;
};

class AgentGamepadSource {
  public:
    virtual ~AgentGamepadSource() = default;
    [[nodiscard]] virtual AgentGamepadBackendInfo info() const = 0;
    [[nodiscard]] virtual std::array<std::optional<AgentGamepadState>, 4> poll() = 0;
    virtual void applyFeedback(const AgentGamepadFeedback &feedback) = 0;

    [[nodiscard]] static std::unique_ptr<AgentGamepadSource> createNative();
};

class AgentGamepadSink {
  public:
    virtual ~AgentGamepadSink() = default;
    [[nodiscard]] virtual AgentGamepadBackendInfo info() const = 0;
    [[nodiscard]] virtual bool apply(const AgentGamepadState &state, QString *error) = 0;
    virtual void releaseAll() noexcept = 0;
    [[nodiscard]] virtual std::vector<AgentGamepadFeedback> takeFeedback() = 0;

    [[nodiscard]] static std::unique_ptr<AgentGamepadSink> createNative();
};

} // namespace remote::agent
