#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>
#include <cmath>
#include <limits>
#include <utility>

// Capability negotiation is deliberately header-only so every consumer of the
// authenticated control channel shares one exact, bounded wire contract.
namespace remote::agent {

enum class AgentSessionMessageType {
    HostCapabilities,
    SessionConfigure,
    SessionState,
    VideoTelemetry
};

enum class AgentSessionMode { PhysicalMirror, VirtualDisplay, StreamScale };

struct AgentSessionResolution {
    int width = 0;
    int height = 0;
    int refreshHz = 0;
    int dpiScale = 100;
};

struct AgentHostCapabilities {
    QList<AgentSessionMode> displayModes;
    QList<AgentSessionResolution> resolutions;
    QStringList codecs;
    int maxFps = 0;
    bool streamScale = false;
    bool secureDesktopCapability = false;
    bool nativeGamepadCapability = false;
};

struct AgentSessionConfigure {
    AgentSessionMode mode = AgentSessionMode::PhysicalMirror;
    int width = 0;
    int height = 0;
    int dpiScale = 100;
    int maxFps = 0;
    QStringList preferredCodecs;
};

struct AgentSessionState {
    AgentSessionMode requestedMode = AgentSessionMode::PhysicalMirror;
    QString status;
    QString errorCode;
    QString desktopState;
    AgentSessionMode actualDisplayMode = AgentSessionMode::PhysicalMirror;
    int actualWidth = 0;
    int actualHeight = 0;
    int actualDpiScale = 100;
    int streamWidth = 0;
    int streamHeight = 0;
    QString activeCodec;
    QString captureBackend;
};

// A bounded snapshot, never a per-frame history. All durations are measured
// locally by the controlled peer; the controller combines them with RTT/2 and
// its own local decode/presentation stages without comparing host clocks.
struct AgentVideoTelemetryReport {
    QString route = QStringLiteral("unknown");
    int sourceFps = 0;
    int captureMicros = 0;
    int encodeQueueMicros = 0;
    int encodeMicros = 0;
    int encodedFrameBytes = 0;
    int videoBufferedBytes = 0;
    int sendBitrateKbps = 0;
    int droppedFrames = 0;
};

struct AgentSessionEnvelope {
    AgentSessionMessageType type = AgentSessionMessageType::HostCapabilities;
    AgentHostCapabilities capabilities;
    AgentSessionConfigure configure;
    AgentSessionState state;
    AgentVideoTelemetryReport videoTelemetry;
};

class AgentSessionProtocol final {
  public:
    static constexpr int Version = 1;
    static constexpr qsizetype MaximumPayloadBytes = 4096;
    static constexpr int MinimumDimension = 64;
    static constexpr int MaximumDimension = 8192;
    static constexpr int MinimumDpiScale = 50;
    static constexpr int MaximumDpiScale = 400;
    static constexpr int MaximumFps = 240;
    static constexpr int MaximumStageMicros = 10'000'000;
    static constexpr int MaximumVideoBufferedBytes = 16 * 1024 * 1024;
    static constexpr int MaximumEncodedFrameBytes = 16 * 1024 * 1024;
    static constexpr int MaximumSendBitrateKbps = 1'000'000;

    [[nodiscard]] static std::optional<QByteArray> encode(const AgentHostCapabilities &value) {
        QJsonArray modes;
        for (const auto mode : value.displayModes)
            modes.append(modeName(mode));
        QJsonArray resolutions;
        for (const auto &resolution : value.resolutions) {
            resolutions.append(QJsonObject{{QStringLiteral("width"), resolution.width},
                                           {QStringLiteral("height"), resolution.height},
                                           {QStringLiteral("refreshHz"), resolution.refreshHz},
                                           {QStringLiteral("dpiScale"), resolution.dpiScale}});
        }
        QJsonArray codecs;
        for (const auto &codec : value.codecs)
            codecs.append(codec);
        return encodeEnvelope(QStringLiteral("host-capabilities"),
                              QJsonObject{{QStringLiteral("displayModes"), modes},
                                          {QStringLiteral("resolutions"), resolutions},
                                          {QStringLiteral("codecs"), codecs},
                                          {QStringLiteral("maxFps"), value.maxFps},
                                          {QStringLiteral("streamScale"), value.streamScale},
                                          {QStringLiteral("secureDesktopCapability"),
                                           value.secureDesktopCapability},
                                          {QStringLiteral("nativeGamepadCapability"),
                                           value.nativeGamepadCapability}});
    }

    [[nodiscard]] static std::optional<QByteArray> encode(const AgentSessionConfigure &value) {
        QJsonArray codecs;
        for (const auto &codec : value.preferredCodecs)
            codecs.append(codec);
        return encodeEnvelope(QStringLiteral("session-configure"),
                              QJsonObject{{QStringLiteral("mode"), modeName(value.mode)},
                                          {QStringLiteral("width"), value.width},
                                          {QStringLiteral("height"), value.height},
                                          {QStringLiteral("dpiScale"), value.dpiScale},
                                          {QStringLiteral("maxFps"), value.maxFps},
                                          {QStringLiteral("preferredCodecs"), codecs}});
    }

    [[nodiscard]] static std::optional<QByteArray> encode(const AgentSessionState &value) {
        return encodeEnvelope(
            QStringLiteral("session-state"),
            QJsonObject{{QStringLiteral("requestedMode"), modeName(value.requestedMode)},
                        {QStringLiteral("status"), value.status},
                        {QStringLiteral("errorCode"), value.errorCode},
                        {QStringLiteral("desktopState"), value.desktopState},
                        {QStringLiteral("actualDisplayMode"), modeName(value.actualDisplayMode)},
                        {QStringLiteral("actualWidth"), value.actualWidth},
                        {QStringLiteral("actualHeight"), value.actualHeight},
                        {QStringLiteral("actualDpiScale"), value.actualDpiScale},
                        {QStringLiteral("streamWidth"), value.streamWidth},
                        {QStringLiteral("streamHeight"), value.streamHeight},
                        {QStringLiteral("activeCodec"), value.activeCodec},
                        {QStringLiteral("captureBackend"), value.captureBackend}});
    }

    [[nodiscard]] static std::optional<QByteArray> encode(
        const AgentVideoTelemetryReport &value) {
        return encodeEnvelope(
            QStringLiteral("video-telemetry"),
            QJsonObject{{QStringLiteral("route"), value.route},
                        {QStringLiteral("sourceFps"), value.sourceFps},
                        {QStringLiteral("captureMicros"), value.captureMicros},
                        {QStringLiteral("encodeQueueMicros"), value.encodeQueueMicros},
                        {QStringLiteral("encodeMicros"), value.encodeMicros},
                        {QStringLiteral("encodedFrameBytes"), value.encodedFrameBytes},
                        {QStringLiteral("videoBufferedBytes"), value.videoBufferedBytes},
                        {QStringLiteral("sendBitrateKbps"), value.sendBitrateKbps},
                        {QStringLiteral("droppedFrames"), value.droppedFrames}});
    }

    [[nodiscard]] static std::optional<AgentSessionEnvelope> decode(const QByteArray &wire) {
        if (wire.isEmpty() || wire.size() > MaximumPayloadBytes)
            return std::nullopt;
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(wire, &error);
        if (error.error != QJsonParseError::NoError || !document.isObject())
            return std::nullopt;
        const auto root = document.object();
        if (!hasOnly(root, {QStringLiteral("protocol"), QStringLiteral("version"),
                            QStringLiteral("type"), QStringLiteral("payload")}) ||
            root.value(QStringLiteral("protocol")) != QStringLiteral("remote.session") ||
            !isInteger(root.value(QStringLiteral("version"))) ||
            root.value(QStringLiteral("version")).toInt(-1) != Version ||
            !root.value(QStringLiteral("type")).isString() ||
            !root.value(QStringLiteral("payload")).isObject())
            return std::nullopt;

        const auto type = root.value(QStringLiteral("type")).toString();
        const auto payload = root.value(QStringLiteral("payload")).toObject();
        AgentSessionEnvelope envelope;
        if (type == QStringLiteral("host-capabilities")) {
            envelope.type = AgentSessionMessageType::HostCapabilities;
            if (!decodeCapabilities(payload, &envelope.capabilities))
                return std::nullopt;
        } else if (type == QStringLiteral("session-configure")) {
            envelope.type = AgentSessionMessageType::SessionConfigure;
            if (!decodeConfigure(payload, &envelope.configure))
                return std::nullopt;
        } else if (type == QStringLiteral("session-state")) {
            envelope.type = AgentSessionMessageType::SessionState;
            if (!decodeState(payload, &envelope.state))
                return std::nullopt;
        } else if (type == QStringLiteral("video-telemetry")) {
            envelope.type = AgentSessionMessageType::VideoTelemetry;
            if (!decodeVideoTelemetry(payload, &envelope.videoTelemetry))
                return std::nullopt;
        } else {
            return std::nullopt;
        }
        return envelope;
    }

  private:
    [[nodiscard]] static QString modeName(const AgentSessionMode mode) {
        switch (mode) {
        case AgentSessionMode::PhysicalMirror: return QStringLiteral("physical-mirror");
        case AgentSessionMode::VirtualDisplay: return QStringLiteral("virtual-display");
        case AgentSessionMode::StreamScale: return QStringLiteral("stream-scale");
        }
        return {};
    }

    [[nodiscard]] static std::optional<AgentSessionMode> parseMode(const QJsonValue &value) {
        if (!value.isString())
            return std::nullopt;
        const auto mode = value.toString();
        if (mode == QStringLiteral("physical-mirror")) return AgentSessionMode::PhysicalMirror;
        if (mode == QStringLiteral("virtual-display")) return AgentSessionMode::VirtualDisplay;
        if (mode == QStringLiteral("stream-scale")) return AgentSessionMode::StreamScale;
        return std::nullopt;
    }

    [[nodiscard]] static bool validDimension(const int value) {
        return value >= MinimumDimension && value <= MaximumDimension;
    }
    [[nodiscard]] static bool validDpi(const int value) {
        return value >= MinimumDpiScale && value <= MaximumDpiScale;
    }
    [[nodiscard]] static bool validFps(const int value) { return value >= 1 && value <= MaximumFps; }
    [[nodiscard]] static bool isInteger(const QJsonValue &value) {
        if (!value.isDouble())
            return false;
        const double number = value.toDouble();
        return std::isfinite(number) && number >= std::numeric_limits<int>::min() &&
               number <= std::numeric_limits<int>::max() && std::floor(number) == number;
    }
    [[nodiscard]] static bool validToken(const QString &value, const int maximum = 64) {
        if (value.isEmpty() || value.size() > maximum)
            return false;
        for (const auto character : value) {
            if (!(character.isLower() || character.isDigit() || character == QChar('-') ||
                  character == QChar('_')))
                return false;
        }
        return true;
    }
    [[nodiscard]] static bool validCodec(const QString &value) {
        return value == QStringLiteral("h264") || value == QStringLiteral("hevc") ||
               value == QStringLiteral("jpeg");
    }
    [[nodiscard]] static bool validVideoRoute(const QString &value) {
        return value == QStringLiteral("unknown") || value == QStringLiteral("rtp") ||
               value == QStringLiteral("data-channel");
    }
    [[nodiscard]] static bool hasOnly(const QJsonObject &object, const QStringList &keys) {
        if (object.size() != keys.size())
            return false;
        for (const auto &key : keys) {
            if (!object.contains(key))
                return false;
        }
        return true;
    }
    [[nodiscard]] static std::optional<QByteArray> encodeEnvelope(const QString &type,
                                                                    const QJsonObject &payload) {
        const auto wire = QJsonDocument(QJsonObject{{QStringLiteral("protocol"),
                                                      QStringLiteral("remote.session")},
                                                     {QStringLiteral("version"), Version},
                                                     {QStringLiteral("type"), type},
                                                     {QStringLiteral("payload"), payload}})
                              .toJson(QJsonDocument::Compact);
        return decode(wire) ? std::optional<QByteArray>(wire) : std::nullopt;
    }
    [[nodiscard]] static bool decodeCodecs(const QJsonValue &value, QStringList *out) {
        if (!value.isArray() || value.toArray().size() > 3)
            return false;
        QStringList parsed;
        for (const auto item : value.toArray()) {
            if (!item.isString() || !validCodec(item.toString()) || parsed.contains(item.toString()))
                return false;
            parsed.append(item.toString());
        }
        *out = parsed;
        return true;
    }
    [[nodiscard]] static bool decodeCapabilities(const QJsonObject &payload,
                                                  AgentHostCapabilities *out) {
        if (!hasOnly(payload, {QStringLiteral("displayModes"), QStringLiteral("resolutions"),
                               QStringLiteral("codecs"), QStringLiteral("maxFps"),
                               QStringLiteral("streamScale"),
                               QStringLiteral("secureDesktopCapability"),
                               QStringLiteral("nativeGamepadCapability")}) ||
            !payload.value(QStringLiteral("displayModes")).isArray() ||
            !payload.value(QStringLiteral("resolutions")).isArray() ||
            !isInteger(payload.value(QStringLiteral("maxFps"))) ||
            !payload.value(QStringLiteral("streamScale")).isBool() ||
            !payload.value(QStringLiteral("secureDesktopCapability")).isBool() ||
            (!payload.value(QStringLiteral("nativeGamepadCapability")).isUndefined() &&
             !payload.value(QStringLiteral("nativeGamepadCapability")).isBool()))
            return false;
        const auto modesValue = payload.value(QStringLiteral("displayModes")).toArray();
        const auto resolutionsValue = payload.value(QStringLiteral("resolutions")).toArray();
        if (modesValue.isEmpty() || modesValue.size() > 2 || resolutionsValue.size() > 16 ||
            !validFps(payload.value(QStringLiteral("maxFps")).toInt()))
            return false;
        AgentHostCapabilities parsed;
        for (const auto item : modesValue) {
            const auto mode = parseMode(item);
            if (!mode || *mode == AgentSessionMode::StreamScale || parsed.displayModes.contains(*mode))
                return false;
            parsed.displayModes.append(*mode);
        }
        for (const auto item : resolutionsValue) {
            if (!item.isObject()) return false;
            const auto resolution = item.toObject();
            if (!hasOnly(resolution, {QStringLiteral("width"), QStringLiteral("height"),
                                      QStringLiteral("refreshHz"), QStringLiteral("dpiScale")}) ||
                !isInteger(resolution.value(QStringLiteral("width"))) ||
                !isInteger(resolution.value(QStringLiteral("height"))) ||
                !isInteger(resolution.value(QStringLiteral("refreshHz"))) ||
                !isInteger(resolution.value(QStringLiteral("dpiScale")))) return false;
            AgentSessionResolution entry{resolution.value(QStringLiteral("width")).toInt(),
                                         resolution.value(QStringLiteral("height")).toInt(),
                                         resolution.value(QStringLiteral("refreshHz")).toInt(),
                                         resolution.value(QStringLiteral("dpiScale")).toInt()};
            if (!validDimension(entry.width) || !validDimension(entry.height) ||
                entry.refreshHz < 1 || entry.refreshHz > MaximumFps || !validDpi(entry.dpiScale)) return false;
            parsed.resolutions.append(entry);
        }
        if (!decodeCodecs(payload.value(QStringLiteral("codecs")), &parsed.codecs)) return false;
        parsed.maxFps = payload.value(QStringLiteral("maxFps")).toInt();
        parsed.streamScale = payload.value(QStringLiteral("streamScale")).toBool();
        parsed.secureDesktopCapability = payload.value(QStringLiteral("secureDesktopCapability")).toBool();
        parsed.nativeGamepadCapability = payload.value(QStringLiteral("nativeGamepadCapability")).toBool();
        *out = parsed;
        return true;
    }
    [[nodiscard]] static bool decodeConfigure(const QJsonObject &payload, AgentSessionConfigure *out) {
        if (!hasOnly(payload, {QStringLiteral("mode"), QStringLiteral("width"),
                               QStringLiteral("height"), QStringLiteral("dpiScale"),
                               QStringLiteral("maxFps"), QStringLiteral("preferredCodecs")}) ||
            !isInteger(payload.value(QStringLiteral("width"))) ||
            !isInteger(payload.value(QStringLiteral("height"))) ||
            !isInteger(payload.value(QStringLiteral("dpiScale"))) ||
            !isInteger(payload.value(QStringLiteral("maxFps")))) return false;
        const auto mode = parseMode(payload.value(QStringLiteral("mode")));
        AgentSessionConfigure parsed{mode.value_or(AgentSessionMode::PhysicalMirror),
                                     payload.value(QStringLiteral("width")).toInt(),
                                     payload.value(QStringLiteral("height")).toInt(),
                                     payload.value(QStringLiteral("dpiScale")).toInt(),
                                     payload.value(QStringLiteral("maxFps")).toInt(), {}};
        if (!mode || !validDimension(parsed.width) || !validDimension(parsed.height) ||
            !validDpi(parsed.dpiScale) || !validFps(parsed.maxFps) ||
            !decodeCodecs(payload.value(QStringLiteral("preferredCodecs")), &parsed.preferredCodecs)) return false;
        *out = parsed;
        return true;
    }
    [[nodiscard]] static bool decodeState(const QJsonObject &payload, AgentSessionState *out) {
        if (!hasOnly(payload, {QStringLiteral("requestedMode"), QStringLiteral("status"),
                               QStringLiteral("errorCode"), QStringLiteral("desktopState"),
                               QStringLiteral("actualDisplayMode"), QStringLiteral("actualWidth"),
                               QStringLiteral("actualHeight"), QStringLiteral("actualDpiScale"),
                               QStringLiteral("streamWidth"), QStringLiteral("streamHeight"),
                               QStringLiteral("activeCodec"), QStringLiteral("captureBackend")}) ||
            !payload.value(QStringLiteral("status")).isString() ||
            !payload.value(QStringLiteral("errorCode")).isString() ||
            !payload.value(QStringLiteral("desktopState")).isString() ||
            !isInteger(payload.value(QStringLiteral("actualWidth"))) ||
            !isInteger(payload.value(QStringLiteral("actualHeight"))) ||
            !isInteger(payload.value(QStringLiteral("actualDpiScale"))) ||
            !isInteger(payload.value(QStringLiteral("streamWidth"))) ||
            !isInteger(payload.value(QStringLiteral("streamHeight"))) ||
            !payload.value(QStringLiteral("activeCodec")).isString() ||
            !payload.value(QStringLiteral("captureBackend")).isString()) return false;
        const auto requested = parseMode(payload.value(QStringLiteral("requestedMode")));
        const auto actual = parseMode(payload.value(QStringLiteral("actualDisplayMode")));
        AgentSessionState parsed{requested.value_or(AgentSessionMode::PhysicalMirror),
                                 payload.value(QStringLiteral("status")).toString(),
                                 payload.value(QStringLiteral("errorCode")).toString(),
                                 payload.value(QStringLiteral("desktopState")).toString(),
                                 actual.value_or(AgentSessionMode::PhysicalMirror),
                                 payload.value(QStringLiteral("actualWidth")).toInt(),
                                 payload.value(QStringLiteral("actualHeight")).toInt(),
                                 payload.value(QStringLiteral("actualDpiScale")).toInt(),
                                 payload.value(QStringLiteral("streamWidth")).toInt(),
                                 payload.value(QStringLiteral("streamHeight")).toInt(),
                                 payload.value(QStringLiteral("activeCodec")).toString(),
                                 payload.value(QStringLiteral("captureBackend")).toString()};
        if (!requested || !actual || parsed.actualDisplayMode == AgentSessionMode::StreamScale ||
            (parsed.status != QStringLiteral("applied") && parsed.status != QStringLiteral("rejected")) ||
            (!parsed.errorCode.isEmpty() && !validToken(parsed.errorCode)) ||
            (parsed.status == QStringLiteral("applied") && !parsed.errorCode.isEmpty()) ||
            (parsed.status == QStringLiteral("rejected") && parsed.errorCode.isEmpty()) ||
            (parsed.desktopState != QStringLiteral("interactive") &&
             parsed.desktopState != QStringLiteral("locked") &&
             parsed.desktopState != QStringLiteral("secure-desktop") &&
             parsed.desktopState != QStringLiteral("disconnected") &&
             parsed.desktopState != QStringLiteral("unknown")) ||
            parsed.actualWidth < 0 || parsed.actualWidth > MaximumDimension ||
            parsed.actualHeight < 0 || parsed.actualHeight > MaximumDimension ||
            (parsed.actualWidth == 0) != (parsed.actualHeight == 0) ||
            !validDpi(parsed.actualDpiScale) || parsed.streamWidth < 0 ||
            parsed.streamWidth > MaximumDimension || parsed.streamHeight < 0 ||
            parsed.streamHeight > MaximumDimension || (parsed.streamWidth == 0) != (parsed.streamHeight == 0) ||
            !validCodec(parsed.activeCodec) || !validToken(parsed.captureBackend)) return false;
        *out = parsed;
        return true;
    }

    [[nodiscard]] static bool decodeVideoTelemetry(const QJsonObject &payload,
                                                   AgentVideoTelemetryReport *out) {
        const QStringList keys{QStringLiteral("route"),
                               QStringLiteral("sourceFps"),
                               QStringLiteral("captureMicros"),
                               QStringLiteral("encodeQueueMicros"),
                               QStringLiteral("encodeMicros"),
                               QStringLiteral("encodedFrameBytes"),
                               QStringLiteral("videoBufferedBytes"),
                               QStringLiteral("sendBitrateKbps"),
                               QStringLiteral("droppedFrames")};
        if (!hasOnly(payload, keys) || !payload.value(QStringLiteral("route")).isString())
            return false;
        for (const auto &key : keys.mid(1)) {
            if (!isInteger(payload.value(key)))
                return false;
        }
        AgentVideoTelemetryReport parsed{
            payload.value(QStringLiteral("route")).toString(),
            payload.value(QStringLiteral("sourceFps")).toInt(),
            payload.value(QStringLiteral("captureMicros")).toInt(),
            payload.value(QStringLiteral("encodeQueueMicros")).toInt(),
            payload.value(QStringLiteral("encodeMicros")).toInt(),
            payload.value(QStringLiteral("encodedFrameBytes")).toInt(),
            payload.value(QStringLiteral("videoBufferedBytes")).toInt(),
            payload.value(QStringLiteral("sendBitrateKbps")).toInt(),
            payload.value(QStringLiteral("droppedFrames")).toInt()};
        if (!validVideoRoute(parsed.route) || parsed.sourceFps < 0 ||
            parsed.sourceFps > MaximumFps || parsed.captureMicros < 0 ||
            parsed.captureMicros > MaximumStageMicros || parsed.encodeQueueMicros < 0 ||
            parsed.encodeQueueMicros > MaximumStageMicros || parsed.encodeMicros < 0 ||
            parsed.encodeMicros > MaximumStageMicros || parsed.encodedFrameBytes < 0 ||
            parsed.encodedFrameBytes > MaximumEncodedFrameBytes ||
            parsed.videoBufferedBytes < 0 ||
            parsed.videoBufferedBytes > MaximumVideoBufferedBytes ||
            parsed.sendBitrateKbps < 0 ||
            parsed.sendBitrateKbps > MaximumSendBitrateKbps || parsed.droppedFrames < 0)
            return false;
        *out = std::move(parsed);
        return true;
    }
};

} // namespace remote::agent
