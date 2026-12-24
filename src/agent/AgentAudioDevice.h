#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <memory>

namespace remote::agent {

class AgentAudioCaptureDevice final : public QObject {
    Q_OBJECT

  public:
    explicit AgentAudioCaptureDevice(QObject *parent = nullptr);
    ~AgentAudioCaptureDevice() override;

    [[nodiscard]] static bool supported() noexcept;
    bool start();
    void stop();
    [[nodiscard]] bool active() const noexcept;
    [[nodiscard]] QString errorMessage() const;

  signals:
    void pcmReady(const QByteArray &pcm);

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

class AgentAudioPlaybackDevice final {
  public:
    AgentAudioPlaybackDevice();
    ~AgentAudioPlaybackDevice();

    [[nodiscard]] static bool supported() noexcept;
    bool start();
    void stop();
    bool enqueue(QByteArray pcm);
    [[nodiscard]] bool active() const noexcept;
    [[nodiscard]] QString errorMessage() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace remote::agent
