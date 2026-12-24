#include "agent/AgentAudioDevice.h"

#include "agent/AgentAudioCodec.h"

#include <atomic>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

#if defined(Q_OS_WIN)
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmsystem.h>
#include <objbase.h>
#include <windows.h>
#elif defined(Q_OS_ANDROID)
#include <aaudio/AAudio.h>
#endif

#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_PIPEWIRE_AUDIO)
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/audio/raw.h>
#include <spa/pod/builder.h>
#endif

#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_ALSA_AUDIO)
#include <alsa/asoundlib.h>
#endif

namespace remote::agent {
namespace {

constexpr int Channels = 2;
constexpr int SampleRate = 48'000;
constexpr int SamplesPerPacket = AgentAudioCodec::DefaultFrameSamples;
constexpr qsizetype BytesPerPacket =
    SamplesPerPacket * Channels * AgentAudioCodec::BytesPerSample;
constexpr std::size_t MaximumPlaybackPackets = 10;

#if defined(Q_OS_WIN)
template <typename T> void releaseCom(T *&object) {
    if (object) {
        object->Release();
        object = nullptr;
    }
}

WAVEFORMATEX pcmFormat() {
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = Channels;
    format.nSamplesPerSec = SampleRate;
    format.wBitsPerSample = 16;
    format.nBlockAlign = format.nChannels * format.wBitsPerSample / 8;
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
    return format;
}

QString hresultText(const QString &operation, const HRESULT result) {
    return QStringLiteral("%1（HRESULT 0x%2）")
        .arg(operation)
        .arg(static_cast<quint32>(result), 8, 16, QLatin1Char('0'));
}
#endif

} // namespace

struct AgentAudioCaptureDevice::Impl {
    explicit Impl(AgentAudioCaptureDevice *owner) : owner(owner) {}

    AgentAudioCaptureDevice *owner = nullptr;
    std::atomic_bool stopping = false;
    std::atomic_bool running = false;
    std::thread worker;
    mutable std::mutex mutex;
    std::condition_variable initialized;
    bool initializationDone = false;
    bool initializationSucceeded = false;
    QString error;
#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_PIPEWIRE_AUDIO)
    pw_main_loop *pipeWireLoop = nullptr;
    pw_stream *pipeWireStream = nullptr;
    QByteArray pipeWirePending;
    bool pipeWireFormatReady = false;
#endif

    void finishInitialization(const bool succeeded, QString message = {}) {
        {
            std::lock_guard lock(mutex);
            initializationDone = true;
            initializationSucceeded = succeeded;
            error = std::move(message);
        }
        initialized.notify_all();
    }

#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_PIPEWIRE_AUDIO)
    static void pipeWireStateChanged(void *data, pw_stream_state, const pw_stream_state state,
                                     const char *message) {
        auto *self = static_cast<Impl *>(data);
        if (state == PW_STREAM_STATE_STREAMING) {
            self->running.store(true);
            self->finishInitialization(true);
        } else if (state == PW_STREAM_STATE_ERROR) {
            self->running.store(false);
            const QString detail = QString::fromUtf8(message ? message : "unknown error");
            self->finishInitialization(
                false, QStringLiteral("无法采集 Linux 系统声音：%1").arg(detail));
            std::lock_guard lock(self->mutex);
            if (self->pipeWireLoop)
                pw_main_loop_quit(self->pipeWireLoop);
        }
    }

    static void pipeWireFormatChanged(void *data, const uint32_t id, const spa_pod *param) {
        if (id != SPA_PARAM_Format || !param)
            return;
        auto *self = static_cast<Impl *>(data);
        spa_audio_info_raw info{};
        self->pipeWireFormatReady = spa_format_audio_raw_parse(param, &info) >= 0 &&
                                    info.format == SPA_AUDIO_FORMAT_S16 &&
                                    info.rate == SampleRate && info.channels == Channels;
    }

    static void pipeWireProcess(void *data) {
        auto *self = static_cast<Impl *>(data);
        pw_buffer *buffer = pw_stream_dequeue_buffer(self->pipeWireStream);
        if (!buffer)
            return;
        spa_buffer *spaBuffer = buffer->buffer;
        if (!self->pipeWireFormatReady || !spaBuffer || spaBuffer->n_datas == 0) {
            pw_stream_queue_buffer(self->pipeWireStream, buffer);
            return;
        }
        const spa_data &plane = spaBuffer->datas[0];
        const spa_chunk *chunk = plane.chunk;
        if (plane.data && chunk && (chunk->flags & SPA_CHUNK_FLAG_CORRUPTED) == 0 &&
            plane.maxsize > 0) {
            const auto offset = static_cast<std::size_t>(chunk->offset % plane.maxsize);
            const auto bytes = static_cast<std::size_t>(chunk->size);
            if (offset <= plane.maxsize && bytes <= plane.maxsize - offset) {
                const auto *source = static_cast<const char *>(plane.data) + offset;
                self->pipeWirePending.append(source, static_cast<qsizetype>(bytes));
                while (self->pipeWirePending.size() >= BytesPerPacket) {
                    QByteArray packet = self->pipeWirePending.left(BytesPerPacket);
                    self->pipeWirePending.remove(0, BytesPerPacket);
                    emit self->owner->pcmReady(packet);
                }
            }
        }
        pw_stream_queue_buffer(self->pipeWireStream, buffer);
    }
#endif

    void run() {
#if defined(Q_OS_WIN)
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool uninitialize = SUCCEEDED(com);
        IMMDeviceEnumerator *enumerator = nullptr;
        IMMDevice *device = nullptr;
        IAudioClient *client = nullptr;
        IAudioCaptureClient *capture = nullptr;
        HRESULT result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                          __uuidof(IMMDeviceEnumerator),
                                          reinterpret_cast<void **>(&enumerator));
        if (SUCCEEDED(result))
            result = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        if (SUCCEEDED(result))
            result = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                      reinterpret_cast<void **>(&client));
        WAVEFORMATEX format = pcmFormat();
        if (SUCCEEDED(result)) {
            constexpr DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK |
                                    AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                    AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            result = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 200'000, 0, &format,
                                        nullptr);
        }
        if (SUCCEEDED(result))
            result = client->GetService(__uuidof(IAudioCaptureClient),
                                        reinterpret_cast<void **>(&capture));
        if (SUCCEEDED(result))
            result = client->Start();
        if (FAILED(result)) {
            finishInitialization(false,
                                 hresultText(QStringLiteral("无法启动 Windows 系统声音采集"),
                                             result));
            releaseCom(capture);
            releaseCom(client);
            releaseCom(device);
            releaseCom(enumerator);
            if (uninitialize)
                CoUninitialize();
            return;
        }
        running.store(true);
        finishInitialization(true);
        QByteArray pending;
        while (!stopping.load()) {
            UINT32 nextFrames = 0;
            result = capture->GetNextPacketSize(&nextFrames);
            if (FAILED(result))
                break;
            if (nextFrames == 0) {
                Sleep(4);
                continue;
            }
            BYTE *data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            result = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (FAILED(result))
                break;
            const qsizetype bytes = static_cast<qsizetype>(frames) * format.nBlockAlign;
            if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0)
                pending.append(QByteArray(bytes, '\0'));
            else if (data && bytes > 0)
                pending.append(reinterpret_cast<const char *>(data), bytes);
            capture->ReleaseBuffer(frames);
            while (pending.size() >= BytesPerPacket) {
                const QByteArray packet = pending.left(BytesPerPacket);
                pending.remove(0, BytesPerPacket);
                emit owner->pcmReady(packet);
            }
        }
        client->Stop();
        running.store(false);
        releaseCom(capture);
        releaseCom(client);
        releaseCom(device);
        releaseCom(enumerator);
        if (uninitialize)
            CoUninitialize();
#elif defined(Q_OS_LINUX) && defined(REMOTE_HAS_PIPEWIRE_AUDIO)
        pw_init(nullptr, nullptr);
        pw_main_loop *loop = pw_main_loop_new(nullptr);
        if (!loop) {
            finishInitialization(false, QStringLiteral("无法创建 PipeWire 音频循环。"));
            return;
        }
        const pw_stream_events events{
            PW_VERSION_STREAM_EVENTS,
            nullptr,
            &Impl::pipeWireStateChanged,
            nullptr,
            nullptr,
            &Impl::pipeWireFormatChanged,
            nullptr,
            nullptr,
            &Impl::pipeWireProcess,
            nullptr,
            nullptr,
            nullptr,
        };
        pw_properties *properties = pw_properties_new(
            PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE,
            "Screen", PW_KEY_STREAM_CAPTURE_SINK, "true", PW_KEY_STREAM_MONITOR, "true",
            nullptr);
        pw_stream *stream = pw_stream_new_simple(pw_main_loop_get_loop(loop),
                                                 "PlaDesk system audio", properties, &events,
                                                 this);
        if (!stream) {
            pw_main_loop_destroy(loop);
            finishInitialization(false, QStringLiteral("无法创建 PipeWire 系统声音流。"));
            return;
        }
        {
            std::lock_guard lock(mutex);
            pipeWireLoop = loop;
            pipeWireStream = stream;
            pipeWirePending.clear();
            pipeWireFormatReady = false;
        }
        std::array<std::byte, 512> storage{};
        spa_pod_builder builder = SPA_POD_BUILDER_INIT(storage.data(), storage.size());
        spa_audio_info_raw format{};
        format.format = SPA_AUDIO_FORMAT_S16;
        format.rate = SampleRate;
        format.channels = Channels;
        const spa_pod *params[] = {
            spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &format)};
        const int connected = pw_stream_connect(
            stream, PW_DIRECTION_INPUT, PW_ID_ANY,
            static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT |
                                         PW_STREAM_FLAG_MAP_BUFFERS |
                                         PW_STREAM_FLAG_RT_PROCESS),
            params, 1);
        if (connected < 0) {
            finishInitialization(false,
                                 QStringLiteral("PipeWire 无法连接默认输出监视流（%1）。")
                                     .arg(connected));
        } else {
            pw_main_loop_run(loop);
        }
        running.store(false);
        {
            std::lock_guard lock(mutex);
            pipeWireLoop = nullptr;
            pipeWireStream = nullptr;
            pipeWirePending.clear();
            pipeWireFormatReady = false;
        }
        pw_stream_destroy(stream);
        pw_main_loop_destroy(loop);
#else
        finishInitialization(false, QStringLiteral("当前被控平台尚未实现系统声音采集。"));
#endif
    }
};

struct AgentAudioPlaybackDevice::Impl {
    std::atomic_bool stopping = false;
    std::atomic_bool running = false;
    std::thread worker;
    mutable std::mutex mutex;
    std::condition_variable ready;
    std::condition_variable initialized;
    std::deque<QByteArray> queue;
    bool initializationDone = false;
    bool initializationSucceeded = false;
    QString error;

    void finishInitialization(const bool succeeded, QString message = {}) {
        {
            std::lock_guard lock(mutex);
            initializationDone = true;
            initializationSucceeded = succeeded;
            error = std::move(message);
        }
        initialized.notify_all();
    }

    bool next(QByteArray *pcm) {
        std::unique_lock lock(mutex);
        ready.wait_for(lock, std::chrono::milliseconds(50),
                       [this] { return stopping.load() || !queue.empty(); });
        if (stopping.load())
            return false;
        if (queue.empty())
            return true;
        *pcm = std::move(queue.front());
        queue.pop_front();
        return true;
    }

    void run() {
#if defined(Q_OS_WIN)
        WAVEFORMATEX format = pcmFormat();
        HWAVEOUT output = nullptr;
        const MMRESULT opened = waveOutOpen(&output, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL);
        if (opened != MMSYSERR_NOERROR) {
            finishInitialization(false, QStringLiteral("无法打开 Windows 音频输出（%1）。")
                                            .arg(opened));
            return;
        }
        running.store(true);
        finishInitialization(true);
        while (!stopping.load()) {
            QByteArray pcm;
            if (!next(&pcm))
                break;
            if (pcm.isEmpty())
                continue;
            WAVEHDR header{};
            header.lpData = pcm.data();
            header.dwBufferLength = static_cast<DWORD>(pcm.size());
            const MMRESULT prepared = waveOutPrepareHeader(output, &header, sizeof(header));
            if (prepared != MMSYSERR_NOERROR)
                continue;
            if (waveOutWrite(output, &header, sizeof(header)) != MMSYSERR_NOERROR) {
                waveOutUnprepareHeader(output, &header, sizeof(header));
                continue;
            }
            while (!stopping.load() && (header.dwFlags & WHDR_DONE) == 0)
                Sleep(2);
            waveOutUnprepareHeader(output, &header, sizeof(header));
        }
        waveOutReset(output);
        waveOutClose(output);
#elif defined(Q_OS_ANDROID)
        AAudioStreamBuilder *builder = nullptr;
        AAudioStream *stream = nullptr;
        aaudio_result_t result = AAudio_createStreamBuilder(&builder);
        if (result == AAUDIO_OK) {
            AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
            AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
            AAudioStreamBuilder_setChannelCount(builder, Channels);
            AAudioStreamBuilder_setSampleRate(builder, SampleRate);
            AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
            AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
            result = AAudioStreamBuilder_openStream(builder, &stream);
        }
        if (builder)
            AAudioStreamBuilder_delete(builder);
        if (result == AAUDIO_OK)
            result = AAudioStream_requestStart(stream);
        if (result != AAUDIO_OK) {
            if (stream)
                AAudioStream_close(stream);
            finishInitialization(false, QStringLiteral("无法打开 Android 低延迟音频输出（%1）。")
                                            .arg(result));
            return;
        }
        running.store(true);
        finishInitialization(true);
        while (!stopping.load()) {
            QByteArray pcm;
            if (!next(&pcm))
                break;
            if (!pcm.isEmpty())
                AAudioStream_write(stream, pcm.constData(), SamplesPerPacket, 100'000'000);
        }
        AAudioStream_requestStop(stream);
        AAudioStream_close(stream);
#elif defined(Q_OS_LINUX) && defined(REMOTE_HAS_ALSA_AUDIO)
        snd_pcm_t *output = nullptr;
        int result = snd_pcm_open(&output, "default", SND_PCM_STREAM_PLAYBACK, 0);
        if (result >= 0)
            result = snd_pcm_set_params(output, SND_PCM_FORMAT_S16_LE,
                                        SND_PCM_ACCESS_RW_INTERLEAVED, Channels, SampleRate, 1,
                                        50'000);
        if (result < 0) {
            if (output)
                snd_pcm_close(output);
            finishInitialization(false,
                                 QStringLiteral("无法打开 Linux 音频输出：%1")
                                     .arg(QString::fromLocal8Bit(snd_strerror(result))));
            return;
        }
        running.store(true);
        finishInitialization(true);
        while (!stopping.load()) {
            QByteArray pcm;
            if (!next(&pcm))
                break;
            if (pcm.isEmpty())
                continue;
            snd_pcm_sframes_t written = snd_pcm_writei(output, pcm.constData(), SamplesPerPacket);
            if (written < 0)
                snd_pcm_recover(output, static_cast<int>(written), 1);
        }
        snd_pcm_drop(output);
        snd_pcm_close(output);
#else
        finishInitialization(false, QStringLiteral("当前控制平台尚未实现远端音频播放。"));
#endif
        running.store(false);
    }
};

AgentAudioCaptureDevice::AgentAudioCaptureDevice(QObject *parent)
    : QObject(parent), m_impl(std::make_unique<Impl>(this)) {}

AgentAudioCaptureDevice::~AgentAudioCaptureDevice() { stop(); }

bool AgentAudioCaptureDevice::supported() noexcept {
#if defined(Q_OS_WIN) || (defined(Q_OS_LINUX) && defined(REMOTE_HAS_PIPEWIRE_AUDIO))
    return true;
#else
    return false;
#endif
}

bool AgentAudioCaptureDevice::start() {
    stop();
    m_impl->stopping.store(false);
    {
        std::lock_guard lock(m_impl->mutex);
        m_impl->initializationDone = false;
        m_impl->initializationSucceeded = false;
        m_impl->error.clear();
    }
    m_impl->worker = std::thread([impl = m_impl.get()] { impl->run(); });
    std::unique_lock lock(m_impl->mutex);
    m_impl->initialized.wait_for(lock, std::chrono::seconds(3),
                                 [this] { return m_impl->initializationDone; });
    const bool succeeded = m_impl->initializationDone && m_impl->initializationSucceeded;
    lock.unlock();
    if (!succeeded)
        stop();
    return succeeded;
}

void AgentAudioCaptureDevice::stop() {
    m_impl->stopping.store(true);
#if defined(Q_OS_LINUX) && defined(REMOTE_HAS_PIPEWIRE_AUDIO)
    {
        std::lock_guard lock(m_impl->mutex);
        if (m_impl->pipeWireLoop)
            pw_main_loop_quit(m_impl->pipeWireLoop);
    }
#endif
    if (m_impl->worker.joinable())
        m_impl->worker.join();
    m_impl->running.store(false);
}

bool AgentAudioCaptureDevice::active() const noexcept { return m_impl->running.load(); }

QString AgentAudioCaptureDevice::errorMessage() const {
    std::lock_guard lock(m_impl->mutex);
    return m_impl->error;
}

AgentAudioPlaybackDevice::AgentAudioPlaybackDevice() : m_impl(std::make_unique<Impl>()) {}

AgentAudioPlaybackDevice::~AgentAudioPlaybackDevice() { stop(); }

bool AgentAudioPlaybackDevice::supported() noexcept {
#if defined(Q_OS_WIN) || defined(Q_OS_ANDROID) || \
    (defined(Q_OS_LINUX) && defined(REMOTE_HAS_ALSA_AUDIO))
    return true;
#else
    return false;
#endif
}

bool AgentAudioPlaybackDevice::start() {
    stop();
    m_impl->stopping.store(false);
    {
        std::lock_guard lock(m_impl->mutex);
        m_impl->queue.clear();
        m_impl->initializationDone = false;
        m_impl->initializationSucceeded = false;
        m_impl->error.clear();
    }
    m_impl->worker = std::thread([impl = m_impl.get()] { impl->run(); });
    std::unique_lock lock(m_impl->mutex);
    m_impl->initialized.wait_for(lock, std::chrono::seconds(3),
                                 [this] { return m_impl->initializationDone; });
    const bool succeeded = m_impl->initializationDone && m_impl->initializationSucceeded;
    lock.unlock();
    if (!succeeded)
        stop();
    return succeeded;
}

void AgentAudioPlaybackDevice::stop() {
    m_impl->stopping.store(true);
    m_impl->ready.notify_all();
    if (m_impl->worker.joinable())
        m_impl->worker.join();
    std::lock_guard lock(m_impl->mutex);
    m_impl->queue.clear();
    m_impl->running.store(false);
}

bool AgentAudioPlaybackDevice::enqueue(QByteArray pcm) {
    if (!active() || pcm.size() != BytesPerPacket)
        return false;
    std::lock_guard lock(m_impl->mutex);
    while (m_impl->queue.size() >= MaximumPlaybackPackets)
        m_impl->queue.pop_front();
    m_impl->queue.push_back(std::move(pcm));
    m_impl->ready.notify_one();
    return true;
}

bool AgentAudioPlaybackDevice::active() const noexcept { return m_impl->running.load(); }

QString AgentAudioPlaybackDevice::errorMessage() const {
    std::lock_guard lock(m_impl->mutex);
    return m_impl->error;
}

} // namespace remote::agent
