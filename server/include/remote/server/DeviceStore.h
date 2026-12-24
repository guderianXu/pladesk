#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct sqlite3;

namespace remote::server {

struct DeviceCapabilities {
    bool screenCapture = false;
    bool audioPlayback = false;
    bool audioCapture = false;
    bool clipboard = false;
    bool fileTransfer = false;
    bool nativeGamepad = false;
    std::uint32_t monitorCount = 0;
};

struct DeviceRecord {
    std::string id;
    std::int64_t accountId = 0;
    std::string displayName;
    std::string platform;
    std::uint32_t protocolVersion = 0;
    std::vector<unsigned char> publicKey;
    DeviceCapabilities capabilities;
    std::int64_t lastSeenAt = 0;
    bool online = false;
    bool busy = false;
};

struct DeviceEnrollment {
    DeviceRecord device;
    std::string credential;
};

enum class AgentSessionState { Offered, Accepted, Rejected, Cancelled };

struct AgentCandidate {
    std::int64_t sequence = 0;
    std::string senderDeviceId;
    std::string value;
    std::string mid;
};

struct AgentCandidateDescription {
    std::string value;
    std::string mid;

    AgentCandidateDescription(std::string candidate, std::string mediaId = "0")
        : value(std::move(candidate)), mid(std::move(mediaId)) {}
};

struct AgentSession {
    std::string id;
    std::string controllerDeviceId;
    std::string controlledDeviceId;
    std::vector<unsigned char> controllerPublicKey;
    std::vector<unsigned char> controlledPublicKey;
    bool participantsRevoked = false;
    AgentSessionState state = AgentSessionState::Offered;
    std::vector<unsigned char> offerEphemeralKey;
    std::vector<unsigned char> offerNonce;
    std::vector<unsigned char> offerSignature;
    std::string offerTransportType;
    std::string offerTransportDescription;
    std::vector<unsigned char> answerEphemeralKey;
    std::vector<unsigned char> answerSignature;
    std::string answerTransportType;
    std::string answerTransportDescription;
    std::vector<AgentCandidate> candidates;
    std::int64_t expiresAt = 0;
};

class DeviceStore {
  public:
    using Clock = std::function<std::int64_t()>;
    static constexpr std::int64_t OnlineLeaseSeconds = 45;
    static constexpr std::int64_t SessionLifetimeSeconds = 120;

    explicit DeviceStore(const std::filesystem::path &databasePath, Clock clock = {});
    ~DeviceStore();

    DeviceStore(const DeviceStore &) = delete;
    DeviceStore &operator=(const DeviceStore &) = delete;

    [[nodiscard]] std::optional<DeviceEnrollment>
    enroll(std::int64_t accountId, std::string_view displayName, std::string_view platform,
           std::uint32_t protocolVersion, const std::vector<unsigned char> &publicKey,
           const DeviceCapabilities &capabilities);
    [[nodiscard]] std::optional<DeviceRecord> authenticate(std::string_view credential) const;
    [[nodiscard]] std::vector<DeviceRecord> list(std::int64_t accountId) const;
    [[nodiscard]] bool heartbeat(std::string_view deviceId, const DeviceCapabilities &capabilities);
    [[nodiscard]] bool rename(std::int64_t accountId, std::string_view deviceId,
                              std::string_view displayName);
    [[nodiscard]] bool revoke(std::int64_t accountId, std::string_view deviceId);

    [[nodiscard]] std::optional<AgentSession> createSession(
        const DeviceRecord &controller, std::string_view controlledDeviceId,
        const std::vector<unsigned char> &ephemeralKey, const std::vector<unsigned char> &nonce,
        const std::vector<unsigned char> &signature, std::string_view transportType,
        std::string_view transportDescription,
        const std::vector<AgentCandidateDescription> &candidates);
    [[nodiscard]] std::vector<AgentSession> incomingSessions(const DeviceRecord &device) const;
    [[nodiscard]] std::optional<AgentSession> session(const DeviceRecord &device,
                                                      std::string_view sessionId) const;
    [[nodiscard]] bool answerSession(const DeviceRecord &device, std::string_view sessionId,
                                     bool accepted, const std::vector<unsigned char> &ephemeralKey,
                                     const std::vector<unsigned char> &signature,
                                     std::string_view transportType,
                                     std::string_view transportDescription,
                                     const std::vector<AgentCandidateDescription> &candidates);
    [[nodiscard]] bool addCandidates(const DeviceRecord &device, std::string_view sessionId,
                                     const std::vector<AgentCandidateDescription> &candidates);
    [[nodiscard]] bool cancelSession(const DeviceRecord &device, std::string_view sessionId);

    [[nodiscard]] static bool validDisplayName(std::string_view value) noexcept;
    [[nodiscard]] static bool validPlatform(std::string_view value) noexcept;
    [[nodiscard]] static bool validCandidate(std::string_view value) noexcept;
    [[nodiscard]] static bool validCandidate(const AgentCandidateDescription &value) noexcept;
    [[nodiscard]] static bool validTransportDescription(std::string_view type,
                                                        std::string_view value) noexcept;

  private:
    void initializeSchema();
    [[nodiscard]] DeviceRecord readDevice(void *statement, int firstColumn) const;
    [[nodiscard]] std::optional<AgentSession> readSession(void *statement) const;
    void loadCandidates(AgentSession &session) const;
    void insertCandidates(std::string_view sessionId, std::string_view senderDeviceId,
                          const std::vector<AgentCandidateDescription> &candidates);
    [[nodiscard]] std::int64_t now() const;

    sqlite3 *m_database = nullptr;
    Clock m_clock;
    mutable std::mutex m_mutex;
};

[[nodiscard]] std::string_view agentSessionStateName(AgentSessionState state) noexcept;

} // namespace remote::server
