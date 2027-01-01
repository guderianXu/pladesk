#include "rdp/FreeRdpBackend.h"

#include "core/RemoteDisplaySizing.h"
#include "rdp/DisplayLayoutRequestGate.h"

#include "rdp/FrameBoundaryTracker.h"
#include "rdp/FallbackFrameCoalescer.h"
#include "rdp/FreeRdpClientBootstrap.h"
#include "rdp/RdpInputFocus.h"
#include "rdp/ReconnectPolicy.h"
#include "rdp/RdpFileClipboard.h"
#include "rdp/RdpClipboardFeaturePolicy.h"
#include "core/ClipboardMimeCodec.h"
#include "core/ClipboardTextCodec.h"

#include <QCryptographicHash>
#include <QLoggingCategory>
#include <QMetaObject>
#include <Qt>

extern "C" {
#include <freerdp/codec/color.h>
#include <freerdp/autodetect.h>
#include <freerdp/altsec.h>
#include <freerdp/channels/disp.h>
#include <freerdp/channels/rdpgfx.h>
#include <freerdp/client/cmdline.h>
#include <freerdp/client.h>
#include <freerdp/client/disp.h>
#include <freerdp/client/cliprdr.h>
#include <freerdp/client/rdpgfx.h>
#include <freerdp/config.h>
#include <freerdp/event.h>
#include <freerdp/error.h>
#include <freerdp/freerdp.h>
#include <freerdp/gdi/gdi.h>
#include <freerdp/gdi/gfx.h>
#include <freerdp/graphics.h>
#include <freerdp/input.h>
#include <freerdp/scancode.h>
#include <freerdp/settings.h>
#include <freerdp/settings_keys.h>
#include <freerdp/update.h>
#include <winpr/synch.h>
#include <winpr/user.h>
}

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <utility>

namespace remote {
namespace {

Q_LOGGING_CATEGORY(rdpPerformanceLog, "remote.performance.rdp")

struct FrameCopyDiagnostics {
    FallbackFrameCoalescer::TimePoint intervalStart = FallbackFrameCoalescer::Clock::now();
    std::chrono::nanoseconds copyTime{};
    quint64 copiedBytes = 0;
    quint64 publishedFrames = 0;
};

struct RemoteContext {
    rdpContext context;
    bool extensionConstructed = false;
    FreeRdpBackend *owner = nullptr;
    pDesktopResize originalDesktopResize = nullptr;
    pEndPaint originalEndPaint = nullptr;
    pSurfaceFrameMarker originalSurfaceFrameMarker = nullptr;
    pFrameMarker originalFrameMarker = nullptr;
    FrameBoundaryTracker frameBoundary;
    FallbackFrameCoalescer fallbackFrame;
    bool resizing = false;
    WorkerStopToken *stopToken = nullptr;
    quint64 attemptId = 0;
    DispClientContext *displayControl = nullptr;
    bool displayControlActivated = false;
    RdpgfxClientContext *graphicsPipeline = nullptr;
    pcRdpgfxEndFrame originalGraphicsEndFrame = nullptr;
    bool graphicsPipelineActive = false;
    DisplayLayoutRequestGate displayLayoutGate;
    bool channelConnectedSubscribed = false;
    bool channelDisconnectedSubscribed = false;
    quint32 reconnectAttempts = 0;
    CliprdrClientContext *clipboard = nullptr;
    enum class ClipboardRequestKind { Text, Html, RawHtml, Png, Dib };
    struct ClipboardRequest {
        ClipboardRequestKind kind = ClipboardRequestKind::Text;
        UINT32 formatId = 0;
    };
    std::deque<ClipboardRequest> clipboardRequests;
    std::optional<ClipboardRequest> clipboardCurrentRequest;
    ClipboardPayload clipboardReceived;
    bool clipboardDiscardCurrentResponse = false;
    quint32 clipboardFormatListsOutstanding = 0;
    bool clipboardInitialFormatListSent = false;
    pNetworkCharacteristicsResult originalNetworkCharacteristicsResult = nullptr;
    pNetworkCharacteristicsSync originalNetworkCharacteristicsSync = nullptr;
    pBandwidthMeasureResults originalBandwidthMeasureResults = nullptr;
    pRTTMeasureResponse originalRttMeasureResponse = nullptr;
    pClientBandwidthMeasureResult originalClientBandwidthMeasureResult = nullptr;
};

BOOL initializeRemoteContext(freerdp *, rdpContext *context)
{
    if (!context)
        return FALSE;

    auto *remote = reinterpret_cast<RemoteContext *>(context);
    remote->extensionConstructed = false;
    remote->owner = nullptr;
    remote->originalDesktopResize = nullptr;
    remote->originalEndPaint = nullptr;
    remote->originalSurfaceFrameMarker = nullptr;
    remote->originalFrameMarker = nullptr;
    remote->resizing = false;
    remote->stopToken = nullptr;
    remote->attemptId = 0;
    remote->displayControl = nullptr;
    remote->displayControlActivated = false;
    remote->graphicsPipeline = nullptr;
    remote->originalGraphicsEndFrame = nullptr;
    remote->graphicsPipelineActive = false;
    remote->channelConnectedSubscribed = false;
    remote->channelDisconnectedSubscribed = false;
    remote->reconnectAttempts = 0;
    remote->clipboard = nullptr;
    remote->clipboardDiscardCurrentResponse = false;
    remote->originalNetworkCharacteristicsResult = nullptr;
    remote->originalNetworkCharacteristicsSync = nullptr;
    remote->originalBandwidthMeasureResults = nullptr;
    remote->originalRttMeasureResponse = nullptr;
    remote->originalClientBandwidthMeasureResult = nullptr;

    bool frameBoundaryConstructed = false;
    bool fallbackFrameConstructed = false;
    bool displayLayoutGateConstructed = false;
    bool clipboardRequestsConstructed = false;
    bool clipboardCurrentRequestConstructed = false;
    try {
        ::new (&remote->frameBoundary) FrameBoundaryTracker();
        frameBoundaryConstructed = true;
        ::new (&remote->fallbackFrame) FallbackFrameCoalescer();
        fallbackFrameConstructed = true;
        ::new (&remote->displayLayoutGate) DisplayLayoutRequestGate();
        displayLayoutGateConstructed = true;
        ::new (&remote->clipboardRequests) std::deque<RemoteContext::ClipboardRequest>();
        clipboardRequestsConstructed = true;
        ::new (&remote->clipboardCurrentRequest)
            std::optional<RemoteContext::ClipboardRequest>();
        clipboardCurrentRequestConstructed = true;
        ::new (&remote->clipboardReceived) ClipboardPayload();
    } catch (...) {
        if (clipboardCurrentRequestConstructed)
            std::destroy_at(&remote->clipboardCurrentRequest);
        if (clipboardRequestsConstructed)
            std::destroy_at(&remote->clipboardRequests);
        if (displayLayoutGateConstructed)
            std::destroy_at(&remote->displayLayoutGate);
        if (fallbackFrameConstructed)
            std::destroy_at(&remote->fallbackFrame);
        if (frameBoundaryConstructed)
            std::destroy_at(&remote->frameBoundary);
        return FALSE;
    }

    remote->extensionConstructed = true;
    return TRUE;
}

void freeRemoteContext(freerdp *, rdpContext *context)
{
    if (!context)
        return;

    auto *remote = reinterpret_cast<RemoteContext *>(context);
    if (!remote->extensionConstructed)
        return;

    remote->clipboardReceived.clear();
    std::destroy_at(&remote->clipboardReceived);
    std::destroy_at(&remote->clipboardCurrentRequest);
    std::destroy_at(&remote->clipboardRequests);
    std::destroy_at(&remote->displayLayoutGate);
    std::destroy_at(&remote->fallbackFrame);
    std::destroy_at(&remote->frameBoundary);
    remote->extensionConstructed = false;
}

struct QtRdpPointer {
    rdpPointer pointer;
    size_t size = 0;
    BYTE *data = nullptr;
};

void channelConnected(void *context, const ChannelConnectedEventArgs *event);
void channelDisconnected(void *context, const ChannelDisconnectedEventArgs *event);
UINT displayControlCaps(DispClientContext *context, UINT32 maxMonitors,
                        UINT32 maxAreaFactorA, UINT32 maxAreaFactorB);
UINT graphicsEndFrame(RdpgfxClientContext *context,
                      const RDPGFX_END_FRAME_PDU *endFrame);
UINT clipboardMonitorReady(CliprdrClientContext *context,
                           const CLIPRDR_MONITOR_READY *ready);
UINT clipboardServerFormatList(CliprdrClientContext *context,
                               const CLIPRDR_FORMAT_LIST *formats);
UINT clipboardServerFormatDataRequest(CliprdrClientContext *context,
                                      const CLIPRDR_FORMAT_DATA_REQUEST *request);
UINT clipboardServerFormatDataResponse(CliprdrClientContext *context,
                                       const CLIPRDR_FORMAT_DATA_RESPONSE *response);
UINT clipboardServerFormatListResponse(CliprdrClientContext *context,
                                       const CLIPRDR_FORMAT_LIST_RESPONSE *response);
UINT clipboardServerFileContentsRequest(CliprdrClientContext *context,
                                        const CLIPRDR_FILE_CONTENTS_REQUEST *request);
BOOL pointerNew(rdpContext *context, rdpPointer *pointer);
void pointerFree(rdpContext *context, rdpPointer *pointer);
BOOL pointerSet(rdpContext *context, rdpPointer *pointer);
BOOL pointerSetNull(rdpContext *context);
BOOL pointerSetDefault(rdpContext *context);
BOOL pointerSetPosition(rdpContext *context, UINT32 x, UINT32 y);
BOOL networkCharacteristicsResult(rdpAutoDetect *autodetect, RDP_TRANSPORT_TYPE transport,
                                  UINT16 sequenceNumber,
                                  const rdpNetworkCharacteristicsResult *result);
BOOL networkCharacteristicsSync(rdpAutoDetect *autodetect, RDP_TRANSPORT_TYPE transport,
                                UINT16 sequenceNumber, UINT32 bandwidth, UINT32 rtt);
BOOL bandwidthMeasureResults(rdpAutoDetect *autodetect, RDP_TRANSPORT_TYPE transport,
                             UINT16 sequenceNumber, UINT16 responseType,
                             UINT32 timeDelta, UINT32 byteCount);
BOOL rttMeasureResponse(rdpAutoDetect *autodetect, RDP_TRANSPORT_TYPE transport,
                        UINT16 sequenceNumber);
BOOL clientBandwidthMeasureResult(rdpAutoDetect *autodetect,
                                  RDP_TRANSPORT_TYPE transport, UINT16 responseType,
                                  UINT16 sequenceNumber, UINT32 timeDelta, UINT32 byteCount);

bool hasInvalidRegion(const rdpContext *context)
{
    return context && context->gdi && context->gdi->primary
        && context->gdi->primary->hdc && context->gdi->primary->hdc->hwnd
        && context->gdi->primary->hdc->hwnd->ninvalid > 0;
}

DWORD fallbackWaitTimeout(RemoteContext *remote)
{
    if (!remote || remote->frameBoundary.markerActive())
        return INFINITE;
    const auto delay = remote->fallbackFrame.delayUntil(
        FallbackFrameCoalescer::Clock::now());
    if (!delay.has_value())
        return INFINITE;
    const auto milliseconds = std::chrono::ceil<std::chrono::milliseconds>(*delay);
    return static_cast<DWORD>(std::clamp<long long>(
        milliseconds.count(), 0, std::numeric_limits<DWORD>::max() - 1LL));
}

BOOL loadChannels(freerdp *instance)
{
    return instance && instance->context
        && freerdp_client_load_addins(instance->context->channels,
                                      instance->context->settings);
}

RemoteContext *remoteContext(rdpContext *context)
{
    return reinterpret_cast<RemoteContext *>(context);
}

RemoteContext *remoteContext(freerdp *instance)
{
    return remoteContext(instance->context);
}

void detachDisplayControl(RemoteContext *remote)
{
    if (!remote)
        return;
    if (remote->displayControl)
        remote->displayControl->custom = nullptr;
    remote->displayControl = nullptr;
    remote->displayControlActivated = false;
}

void detachGraphicsPipeline(RemoteContext *remote)
{
    if (!remote || !remote->graphicsPipeline)
        return;

    RdpgfxClientContext *graphics = remote->graphicsPipeline;
    if (graphics->EndFrame == &graphicsEndFrame)
        graphics->EndFrame = remote->originalGraphicsEndFrame;
    if (remote->context.gdi)
        gdi_graphics_pipeline_uninit(remote->context.gdi, graphics);

    remote->graphicsPipeline = nullptr;
    remote->originalGraphicsEndFrame = nullptr;
    remote->graphicsPipelineActive = false;
    remote->frameBoundary.reset();
    remote->fallbackFrame.cancel();
}

void detachClipboard(RemoteContext *remote)
{
    if (!remote || !remote->clipboard)
        return;
    if (remote->clipboard->custom == remote)
        remote->clipboard->custom = nullptr;
    remote->clipboard = nullptr;
    remote->clipboardRequests.clear();
    remote->clipboardCurrentRequest.reset();
    remote->clipboardReceived.clear();
    remote->clipboardDiscardCurrentResponse = false;
    remote->clipboardFormatListsOutstanding = 0;
    remote->clipboardInitialFormatListSent = false;
}

UINT sendClipboardFormatList(RemoteContext *remote)
{
    if (!remote || !remote->clipboard || !remote->clipboard->ClientFormatList)
        return CHANNEL_RC_NOT_INITIALIZED;
    if (!remote->owner)
        return CHANNEL_RC_NOT_INITIALIZED;
    const auto payload = remote->owner->localClipboard(remote->attemptId);
    if (!payload.has_value())
        return CHANNEL_RC_NOT_INITIALIZED;

    constexpr UINT32 htmlFormatId = 0xC000;
    constexpr UINT32 pngFormatId = 0xC001;
    constexpr UINT32 fileFormatId = 0xC002;
    std::array<CLIPRDR_FORMAT, 5> formats{};
    UINT32 count = 0;
    if (payload->hasText)
        formats[count++] = {CF_UNICODETEXT, nullptr};
    if (payload->hasHtml)
        formats[count++] = {htmlFormatId, const_cast<char *>("HTML Format")};
    if (payload->hasImage) {
        formats[count++] = {CF_DIB, nullptr};
        formats[count++] = {pngFormatId, const_cast<char *>("image/png")};
    }
    if (payload->hasFile)
        formats[count++] = {fileFormatId, const_cast<char *>("FileGroupDescriptorW")};
    CLIPRDR_FORMAT_LIST list{};
    list.common.msgType = CB_FORMAT_LIST;
    list.numFormats = count;
    list.formats = count > 0 ? formats.data() : nullptr;
    const bool expectResponse = count > 0 || !remote->clipboardInitialFormatListSent;
    const UINT result = remote->clipboard->ClientFormatList(remote->clipboard, &list);
    if (payload->hasFile) {
        if (result == CHANNEL_RC_OK)
            qCInfo(rdpPerformanceLog) << "RDP file clipboard: format announced to server";
        else
            qCWarning(rdpPerformanceLog) << "RDP file clipboard: format announcement failed"
                                         << result;
    }
    if (result == CHANNEL_RC_OK) {
        remote->clipboardInitialFormatListSent = true;
        if (expectResponse && remote->clipboardFormatListsOutstanding < 1024)
            ++remote->clipboardFormatListsOutstanding;
    }
    return result;
}

UINT requestNextClipboardFormat(RemoteContext *remote)
{
    if (!remote || !remote->clipboard || !remote->clipboard->ClientFormatDataRequest)
        return CHANNEL_RC_NOT_INITIALIZED;
    if (remote->clipboardCurrentRequest.has_value())
        return CHANNEL_RC_OK;
    if (remote->clipboardRequests.empty()) {
        if (remote->owner && !remote->clipboardReceived.isEmpty())
            emit remote->owner->remoteClipboard(remote->attemptId,
                                                remote->clipboardReceived);
        remote->clipboardReceived.clear();
        return CHANNEL_RC_OK;
    }
    remote->clipboardCurrentRequest = remote->clipboardRequests.front();
    remote->clipboardRequests.pop_front();
    CLIPRDR_FORMAT_DATA_REQUEST request{};
    request.common.msgType = CB_FORMAT_DATA_REQUEST;
    request.requestedFormatId = remote->clipboardCurrentRequest->formatId;
    const UINT result = remote->clipboard->ClientFormatDataRequest(remote->clipboard, &request);
    if (result != CHANNEL_RC_OK)
        remote->clipboardCurrentRequest.reset();
    return result;
}

void unsubscribeDisplayEvents(RemoteContext *remote)
{
    if (!remote || !remote->context.pubSub)
        return;
    if (remote->channelDisconnectedSubscribed) {
        PubSub_UnsubscribeChannelDisconnected(remote->context.pubSub, &channelDisconnected);
        remote->channelDisconnectedSubscribed = false;
    }
    if (remote->channelConnectedSubscribed) {
        PubSub_UnsubscribeChannelConnected(remote->context.pubSub, &channelConnected);
        remote->channelConnectedSubscribed = false;
    }
}

bool sendResize(RemoteContext *remote, quint32 width, quint32 height,
                quint32 desktopScaleFactor)
{
    if (!remote || !remote->displayControl || !remote->displayControlActivated)
        return false;

    rdpSettings *settings = remote->context.settings;
    if (!settings)
        return false;

    if (desktopScaleFactor < 100 || desktopScaleFactor > 500)
        return false;

    constexpr quint32 deviceScaleFactor = 100;
    const quint64 monitorOverrides = freerdp_settings_get_uint64(
        settings, FreeRDP_MonitorOverrideFlags)
        | FREERDP_MONITOR_OVERRIDE_DESKTOP_SCALE
        | FREERDP_MONITOR_OVERRIDE_DEVICE_SCALE;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_DesktopScaleFactor,
                                     desktopScaleFactor)
        || !freerdp_settings_set_uint32(settings, FreeRDP_DeviceScaleFactor,
                                        deviceScaleFactor)
        || !freerdp_settings_set_uint64(settings, FreeRDP_MonitorOverrideFlags,
                                        monitorOverrides)) {
        return false;
    }

    DISPLAY_CONTROL_MONITOR_LAYOUT layout{};
    layout.Flags = DISPLAY_CONTROL_MONITOR_PRIMARY;
    layout.Width = width;
    layout.Height = height;
    layout.Orientation = ORIENTATION_LANDSCAPE;
    layout.DesktopScaleFactor = desktopScaleFactor;
    layout.DeviceScaleFactor = deviceScaleFactor;

    // RDPEDISP expects physical size in millimetres. Match FreeRDP's desktop
    // clients and assume a conservative 75 DPI when no monitor metadata exists.
    layout.PhysicalWidth = std::clamp<quint32>(
        static_cast<quint32>(width / 75.0 * 25.4),
        DISPLAY_CONTROL_MIN_PHYSICAL_MONITOR_WIDTH,
        DISPLAY_CONTROL_MAX_PHYSICAL_MONITOR_WIDTH);
    layout.PhysicalHeight = std::clamp<quint32>(
        static_cast<quint32>(height / 75.0 * 25.4),
        DISPLAY_CONTROL_MIN_PHYSICAL_MONITOR_HEIGHT,
        DISPLAY_CONTROL_MAX_PHYSICAL_MONITOR_HEIGHT);

    const UINT result = remote->displayControl->SendMonitorLayout
        ? remote->displayControl->SendMonitorLayout(remote->displayControl, 1, &layout)
        : CHANNEL_RC_NOT_INITIALIZED;
    return result == CHANNEL_RC_OK;
}

bool sendPendingDisplayLayout(RemoteContext *remote)
{
    if (!remote || !remote->displayLayoutGate.shouldTransmit())
        return true;
    const RemoteDisplayLayout layout = remote->displayLayoutGate.requested();
    if (!sendResize(remote, layout.width, layout.height, layout.desktopScaleFactor))
        return false;
    remote->displayLayoutGate.markTransmitted();
    qCInfo(rdpPerformanceLog).nospace()
        << "RDPEDISP layout sent " << layout.width << 'x' << layout.height
        << " scale=" << layout.desktopScaleFactor << '%';
    return true;
}

void channelConnected(void *context, const ChannelConnectedEventArgs *event)
{
    if (!context || !event || !event->name)
        return;

    auto *remote = remoteContext(static_cast<rdpContext *>(context));
    if (!remote)
        return;

    if (std::strcmp(event->name, DISP_DVC_CHANNEL_NAME) == 0) {
        auto *display = static_cast<DispClientContext *>(event->pInterface);
        if (!display)
            return;
        remote->displayControl = display;
        display->custom = remote;
        display->DisplayControlCaps = &displayControlCaps;
        return;
    }

    if (std::strcmp(event->name, CLIPRDR_SVC_CHANNEL_NAME) == 0) {
        auto *clipboard = static_cast<CliprdrClientContext *>(event->pInterface);
        if (!clipboard)
            return;
        detachClipboard(remote);
        remote->clipboard = clipboard;
        clipboard->custom = remote;
        clipboard->MonitorReady = &clipboardMonitorReady;
        clipboard->ServerFormatList = &clipboardServerFormatList;
        clipboard->ServerFormatListResponse = &clipboardServerFormatListResponse;
        clipboard->ServerFormatDataRequest = &clipboardServerFormatDataRequest;
        clipboard->ServerFormatDataResponse = &clipboardServerFormatDataResponse;
        clipboard->ServerFileContentsRequest = &clipboardServerFileContentsRequest;
        return;
    }

    if (std::strcmp(event->name, RDPGFX_DVC_CHANNEL_NAME) != 0
        || !remote->context.gdi)
        return;

    auto *graphics = static_cast<RdpgfxClientContext *>(event->pInterface);
    if (!graphics)
        return;

    detachGraphicsPipeline(remote);
    if (!gdi_graphics_pipeline_init(remote->context.gdi, graphics)) {
        qWarning("Unable to initialize the FreeRDP graphics pipeline");
        return;
    }

    remote->graphicsPipeline = graphics;
    remote->originalGraphicsEndFrame = graphics->EndFrame;
    if (!remote->originalGraphicsEndFrame) {
        detachGraphicsPipeline(remote);
        qWarning("FreeRDP graphics pipeline did not install an EndFrame callback");
        return;
    }
    graphics->EndFrame = &graphicsEndFrame;
    remote->graphicsPipelineActive = true;
    remote->frameBoundary.reset();
    remote->fallbackFrame.cancel();
    qCInfo(rdpPerformanceLog)
        << "FreeRDP RDPGFX graphics pipeline active"
#if defined(WITH_GFX_H264)
        << "H264=enabled"
#else
        << "H264=disabled"
#endif
#if defined(WITH_VAAPI)
        << "VAAPI=enabled";
#else
        << "VAAPI=disabled";
#endif
}

void channelDisconnected(void *context, const ChannelDisconnectedEventArgs *event)
{
    if (!context || !event || !event->name)
        return;

    auto *remote = remoteContext(static_cast<rdpContext *>(context));
    if (!remote)
        return;

    if (std::strcmp(event->name, DISP_DVC_CHANNEL_NAME) == 0) {
        auto *display = static_cast<DispClientContext *>(event->pInterface);
        remote->displayControl = nullptr;
        remote->displayControlActivated = false;
        if (display)
            display->custom = nullptr;
        return;
    }

    if (std::strcmp(event->name, CLIPRDR_SVC_CHANNEL_NAME) == 0) {
        detachClipboard(remote);
        return;
    }

    if (std::strcmp(event->name, RDPGFX_DVC_CHANNEL_NAME) == 0)
        detachGraphicsPipeline(remote);
}

UINT clipboardMonitorReady(CliprdrClientContext *context,
                           const CLIPRDR_MONITOR_READY *)
{
    if (!context || !context->custom || !context->ClientCapabilities)
        return ERROR_INVALID_PARAMETER;
    auto *remote = static_cast<RemoteContext *>(context->custom);
    CLIPRDR_GENERAL_CAPABILITY_SET general{};
    general.capabilitySetType = CB_CAPSTYPE_GENERAL;
    general.capabilitySetLength = CB_CAPSTYPE_GENERAL_LEN;
    general.version = CB_CAPS_VERSION_2;
    general.generalFlags = CB_USE_LONG_FORMAT_NAMES | CB_STREAM_FILECLIP_ENABLED
        | CB_FILECLIP_NO_FILE_PATHS | CB_HUGE_FILE_SUPPORT_ENABLED;
    CLIPRDR_CAPABILITIES capabilities{};
    capabilities.common.msgType = CB_CLIP_CAPS;
    capabilities.cCapabilitiesSets = 1;
    capabilities.capabilitySets = reinterpret_cast<CLIPRDR_CAPABILITY_SET *>(&general);
    const UINT result = context->ClientCapabilities(context, &capabilities);
    return result == CHANNEL_RC_OK ? sendClipboardFormatList(remote) : result;
}

UINT clipboardServerFormatListResponse(CliprdrClientContext *context,
                                       const CLIPRDR_FORMAT_LIST_RESPONSE *response)
{
    if (!context || !context->custom || !response)
        return ERROR_INVALID_PARAMETER;
    auto *remote = static_cast<RemoteContext *>(context->custom);
    if (remote->clipboardFormatListsOutstanding > 0)
        --remote->clipboardFormatListsOutstanding;
    if (remote->owner) {
        const auto payload = remote->owner->localClipboard(remote->attemptId);
        if (payload && payload->hasFile)
            qCInfo(rdpPerformanceLog) << "RDP file clipboard: server format response"
                                      << response->common.msgFlags;
    }
    if ((response->common.msgFlags & CB_RESPONSE_FAIL) != 0)
        qCWarning(rdpPerformanceLog) << "RDP server rejected clipboard formats";
    return CHANNEL_RC_OK;
}

UINT clipboardServerFormatList(CliprdrClientContext *context,
                               const CLIPRDR_FORMAT_LIST *formats)
{
    if (!context || !context->custom || !formats || !context->ClientFormatListResponse)
        return ERROR_INVALID_PARAMETER;
    CLIPRDR_FORMAT_LIST_RESPONSE response{};
    response.common.msgType = CB_FORMAT_LIST_RESPONSE;
    response.common.msgFlags = CB_RESPONSE_OK;
    UINT result = context->ClientFormatListResponse(context, &response);
    if (result != CHANNEL_RC_OK)
        return result;
    auto *remote = static_cast<RemoteContext *>(context->custom);
    if (formats->numFormats > 0 && !formats->formats)
        return ERROR_INVALID_DATA;

    if (remote->clipboardCurrentRequest.has_value())
        remote->clipboardDiscardCurrentResponse = true;
    remote->clipboardRequests.clear();
    remote->clipboardReceived.clear();

    std::optional<UINT32> unicode;
    std::optional<RemoteContext::ClipboardRequest> html;
    std::optional<RemoteContext::ClipboardRequest> image;
    for (UINT32 index = 0; index < formats->numFormats; ++index) {
        const CLIPRDR_FORMAT &format = formats->formats[index];
        const QByteArray name = format.formatName
            ? QByteArray(format.formatName) : QByteArray{};
        if (format.formatId == CF_UNICODETEXT) {
            unicode = format.formatId;
        } else if (name.compare("HTML Format", Qt::CaseInsensitive) == 0) {
            html = RemoteContext::ClipboardRequest{
                RemoteContext::ClipboardRequestKind::Html, format.formatId};
        } else if (!html.has_value()
                   && name.compare("text/html", Qt::CaseInsensitive) == 0) {
            html = RemoteContext::ClipboardRequest{
                RemoteContext::ClipboardRequestKind::RawHtml, format.formatId};
        } else if (name.compare("image/png", Qt::CaseInsensitive) == 0) {
            image = RemoteContext::ClipboardRequest{
                RemoteContext::ClipboardRequestKind::Png, format.formatId};
        } else if (!image.has_value() && format.formatId == CF_DIB) {
            image = RemoteContext::ClipboardRequest{
                RemoteContext::ClipboardRequestKind::Dib, format.formatId};
        }
    }
    if (unicode.has_value()) {
        remote->clipboardRequests.push_back({
            RemoteContext::ClipboardRequestKind::Text, *unicode});
    }
    if (html.has_value())
        remote->clipboardRequests.push_back(*html);
    if (image.has_value())
        remote->clipboardRequests.push_back(*image);

    return remote->clipboardCurrentRequest.has_value()
        ? CHANNEL_RC_OK : requestNextClipboardFormat(remote);
}

UINT clipboardServerFormatDataRequest(CliprdrClientContext *context,
                                      const CLIPRDR_FORMAT_DATA_REQUEST *request)
{
    if (!context || !context->custom || !request || !context->ClientFormatDataResponse)
        return ERROR_INVALID_PARAMETER;
    auto *remote = static_cast<RemoteContext *>(context->custom);
    CLIPRDR_FORMAT_DATA_RESPONSE response{};
    response.common.msgType = CB_FORMAT_DATA_RESPONSE;
    if (!remote->owner) {
        response.common.msgFlags = CB_RESPONSE_FAIL;
        return context->ClientFormatDataResponse(context, &response);
    }

    auto payload = remote->owner->localClipboard(remote->attemptId);
    if (!payload.has_value()) {
        response.common.msgFlags = CB_RESPONSE_FAIL;
        return context->ClientFormatDataResponse(context, &response);
    }

    std::optional<QByteArray> encoded;
    switch (request->requestedFormatId) {
    case CF_UNICODETEXT:
        if (payload->hasText)
            encoded = ClipboardTextCodec::encode(payload->text);
        break;
    case CF_DIB:
        if (payload->hasImage)
            encoded = ClipboardMimeCodec::encodeDib(payload->png);
        break;
    case 0xC000:
        if (payload->hasHtml)
            encoded = ClipboardMimeCodec::encodeHtmlFormat(payload->html);
        break;
    case 0xC001:
        if (payload->hasImage)
            encoded = ClipboardMimeCodec::normalizedPng(payload->png);
        break;
    case 0xC002:
        if (payload->hasFile) {
            qCInfo(rdpPerformanceLog) << "RDP file clipboard: server requested descriptor";
            encoded = RdpFileClipboard::descriptor(*payload);
        }
        break;
    default:
        break;
    }
    payload->clear();
    if (!encoded.has_value()) {
        if (request->requestedFormatId == 0xC002)
            qCWarning(rdpPerformanceLog) << "RDP file clipboard descriptor unavailable";
        response.common.msgFlags = CB_RESPONSE_FAIL;
        return context->ClientFormatDataResponse(context, &response);
    }
    response.common.msgFlags = CB_RESPONSE_OK;
    response.common.dataLen = static_cast<UINT32>(encoded->size());
    response.requestedFormatData = reinterpret_cast<const BYTE *>(encoded->constData());
    const UINT result = context->ClientFormatDataResponse(context, &response);
    encoded->fill('\0');
    return result;
}

UINT clipboardServerFileContentsRequest(CliprdrClientContext *context,
                                        const CLIPRDR_FILE_CONTENTS_REQUEST *request)
{
    if (!context || !context->custom || !request || !context->ClientFileContentsResponse)
        return ERROR_INVALID_PARAMETER;
    auto *remote = static_cast<RemoteContext *>(context->custom);
    CLIPRDR_FILE_CONTENTS_RESPONSE response{};
    response.common.msgType = CB_FILECONTENTS_RESPONSE;
    response.streamId = request->streamId;

    std::optional<QByteArray> data;
    if (remote->owner && request->listIndex == 0 && !request->haveClipDataId) {
        const auto payload = remote->owner->localClipboard(remote->attemptId);
        if (payload && payload->hasFile) {
            if (request->dwFlags == FILECONTENTS_SIZE && request->cbRequested == 8) {
                data = RdpFileClipboard::size(*payload);
            } else if (request->dwFlags == FILECONTENTS_RANGE) {
                const quint64 offset = (static_cast<quint64>(request->nPositionHigh) << 32)
                    | request->nPositionLow;
                data = RdpFileClipboard::range(*payload, offset, request->cbRequested);
            }
        }
    }
    response.common.msgFlags = data ? CB_RESPONSE_OK : CB_RESPONSE_FAIL;
    if (!data)
        qCWarning(rdpPerformanceLog) << "RDP file clipboard read rejected"
                                     << "index=" << request->listIndex
                                     << "flags=" << request->dwFlags
                                     << "length=" << request->cbRequested;
    if (data) {
        if (request->dwFlags == FILECONTENTS_SIZE || request->nPositionLow == 0)
            qCInfo(rdpPerformanceLog) << "RDP file clipboard: served file data"
                                      << "flags=" << request->dwFlags
                                      << "bytes=" << data->size();
        response.cbRequested = static_cast<UINT32>(data->size());
        response.requestedData = reinterpret_cast<const BYTE *>(data->constData());
    }
    return context->ClientFileContentsResponse(context, &response);
}

UINT clipboardServerFormatDataResponse(CliprdrClientContext *context,
                                       const CLIPRDR_FORMAT_DATA_RESPONSE *response)
{
    if (!context || !context->custom || !response)
        return ERROR_INVALID_PARAMETER;
    auto *remote = static_cast<RemoteContext *>(context->custom);
    if (!remote->clipboardCurrentRequest.has_value())
        return CHANNEL_RC_OK;

    const auto request = *remote->clipboardCurrentRequest;
    remote->clipboardCurrentRequest.reset();
    if (remote->clipboardDiscardCurrentResponse) {
        remote->clipboardDiscardCurrentResponse = false;
        return requestNextClipboardFormat(remote);
    }

    if ((response->common.msgFlags & CB_RESPONSE_FAIL) == 0) {
        switch (request.kind) {
        case RemoteContext::ClipboardRequestKind::Text: {
            const auto text = ClipboardTextCodec::decode(response->requestedFormatData,
                                                         response->common.dataLen);
            if (text.has_value()) {
                remote->clipboardReceived.hasText = true;
                remote->clipboardReceived.text = *text;
            }
            break;
        }
        case RemoteContext::ClipboardRequestKind::Html: {
            const auto html = ClipboardMimeCodec::decodeHtmlFormat(
                response->requestedFormatData, response->common.dataLen);
            if (html.has_value()) {
                remote->clipboardReceived.hasHtml = true;
                remote->clipboardReceived.html = *html;
            }
            break;
        }
        case RemoteContext::ClipboardRequestKind::RawHtml:
            if (response->common.dataLen <= ClipboardMimeCodec::maximumHtmlBytes
                && (response->requestedFormatData || response->common.dataLen == 0)) {
                remote->clipboardReceived.hasHtml = true;
                remote->clipboardReceived.html = QString::fromUtf8(
                    reinterpret_cast<const char *>(response->requestedFormatData),
                    static_cast<qsizetype>(response->common.dataLen));
            }
            break;
        case RemoteContext::ClipboardRequestKind::Png: {
            if (!response->requestedFormatData
                || response->common.dataLen > ClipboardMimeCodec::maximumImageBytes) {
                break;
            }
            const QByteArray png(
                reinterpret_cast<const char *>(response->requestedFormatData),
                static_cast<qsizetype>(response->common.dataLen));
            const auto normalized = ClipboardMimeCodec::normalizedPng(png);
            if (normalized.has_value()) {
                remote->clipboardReceived.hasImage = true;
                remote->clipboardReceived.png = *normalized;
            }
            break;
        }
        case RemoteContext::ClipboardRequestKind::Dib: {
            const auto png = ClipboardMimeCodec::decodeDib(
                response->requestedFormatData, response->common.dataLen);
            if (png.has_value()) {
                remote->clipboardReceived.hasImage = true;
                remote->clipboardReceived.png = *png;
            }
            break;
        }
        }
    }
    return requestNextClipboardFormat(remote);
}

BOOL pointerNew(rdpContext *context, rdpPointer *pointer)
{
    auto *qtPointer = reinterpret_cast<QtRdpPointer *>(pointer);
    if (!context || !context->gdi || !qtPointer || pointer->width == 0 || pointer->height == 0)
        return FALSE;
    qtPointer->size = 4ULL * pointer->width * pointer->height;
    qtPointer->data = static_cast<BYTE *>(malloc(qtPointer->size));
    if (!qtPointer->data)
        return FALSE;
    if (!freerdp_image_copy_from_pointer_data(
            qtPointer->data, PIXEL_FORMAT_BGRA32, 0, 0, 0, pointer->width, pointer->height,
            pointer->xorMaskData, pointer->lengthXorMask, pointer->andMaskData,
            pointer->lengthAndMask, pointer->xorBpp, &context->gdi->palette)) {
        free(qtPointer->data);
        qtPointer->data = nullptr;
        return FALSE;
    }
    return TRUE;
}

void pointerFree(rdpContext *, rdpPointer *pointer)
{
    auto *qtPointer = reinterpret_cast<QtRdpPointer *>(pointer);
    if (qtPointer)
        free(qtPointer->data);
}

BOOL pointerSet(rdpContext *context, rdpPointer *pointer)
{
    auto *remote = remoteContext(context);
    auto *qtPointer = reinterpret_cast<QtRdpPointer *>(pointer);
    if (!remote || !remote->owner || !qtPointer || !qtPointer->data)
        return FALSE;
    const QImage view(qtPointer->data, static_cast<int>(pointer->width),
                      static_cast<int>(pointer->height),
                      static_cast<qsizetype>(pointer->width) * 4, QImage::Format_ARGB32);
    const QImage image = view.copy();
    if (image.isNull())
        return FALSE;
    emit remote->owner->remoteCursorImage(
        remote->attemptId, image,
        std::clamp<int>(static_cast<int>(pointer->xPos), 0, image.width() - 1),
        std::clamp<int>(static_cast<int>(pointer->yPos), 0, image.height() - 1));
    return TRUE;
}

BOOL pointerSetNull(rdpContext *context)
{
    auto *remote = remoteContext(context);
    if (remote && remote->owner)
        emit remote->owner->remoteCursorHidden(remote->attemptId);
    return TRUE;
}

BOOL pointerSetDefault(rdpContext *context)
{
    auto *remote = remoteContext(context);
    if (remote && remote->owner)
        emit remote->owner->remoteCursorDefault(remote->attemptId);
    return TRUE;
}

BOOL pointerSetPosition(rdpContext *, UINT32, UINT32)
{
    // Do not warp the local pointer when a scaled remote desktop reports an
    // absolute pointer position. Local input already supplies the visible position.
    return TRUE;
}

void publishNetworkMetrics(rdpAutoDetect *autodetect, quint32 rtt, quint32 bandwidth)
{
    auto *remote = autodetect && autodetect->context
        ? remoteContext(autodetect->context) : nullptr;
    if (remote && remote->owner)
        emit remote->owner->networkMetrics(remote->attemptId, rtt, bandwidth);
}

BOOL networkCharacteristicsResult(rdpAutoDetect *autodetect, RDP_TRANSPORT_TYPE transport,
                                  UINT16 sequenceNumber,
                                  const rdpNetworkCharacteristicsResult *result)
{
    auto *remote = autodetect && autodetect->context
        ? remoteContext(autodetect->context) : nullptr;
    const BOOL ok = remote && remote->originalNetworkCharacteristicsResult
        ? remote->originalNetworkCharacteristicsResult(autodetect, transport, sequenceNumber, result)
        : TRUE;
    if (ok && result)
        publishNetworkMetrics(autodetect, result->averageRTT, result->bandwidth);
    return ok;
}

BOOL networkCharacteristicsSync(rdpAutoDetect *autodetect, RDP_TRANSPORT_TYPE transport,
                                UINT16 sequenceNumber, UINT32 bandwidth, UINT32 rtt)
{
    auto *remote = autodetect && autodetect->context
        ? remoteContext(autodetect->context) : nullptr;
    const BOOL ok = remote && remote->originalNetworkCharacteristicsSync
        ? remote->originalNetworkCharacteristicsSync(autodetect, transport, sequenceNumber,
                                                      bandwidth, rtt)
        : TRUE;
    if (ok)
        publishNetworkMetrics(autodetect, rtt, bandwidth);
    return ok;
}

BOOL bandwidthMeasureResults(rdpAutoDetect *autodetect, RDP_TRANSPORT_TYPE transport,
                             UINT16 sequenceNumber, UINT16 responseType,
                             UINT32 timeDelta, UINT32 byteCount)
{
    auto *remote = autodetect && autodetect->context
        ? remoteContext(autodetect->context) : nullptr;
    const BOOL ok = remote && remote->originalBandwidthMeasureResults
        ? remote->originalBandwidthMeasureResults(autodetect, transport, sequenceNumber,
                                                  responseType, timeDelta, byteCount)
        : TRUE;
    if (ok && timeDelta > 0) {
        const quint64 bandwidth = static_cast<quint64>(byteCount) * 8ULL / timeDelta;
        const auto bounded = static_cast<quint32>(
            std::min<quint64>(bandwidth, UINT32_MAX));
        autodetect->netCharBandwidth = bounded;
        publishNetworkMetrics(autodetect, autodetect->netCharAverageRTT, bounded);
    }
    return ok;
}

BOOL rttMeasureResponse(rdpAutoDetect *autodetect, RDP_TRANSPORT_TYPE transport,
                        UINT16 sequenceNumber)
{
    auto *remote = autodetect && autodetect->context
        ? remoteContext(autodetect->context) : nullptr;
    const BOOL ok = remote && remote->originalRttMeasureResponse
        ? remote->originalRttMeasureResponse(autodetect, transport, sequenceNumber)
        : TRUE;
    if (ok)
        publishNetworkMetrics(autodetect, autodetect->netCharAverageRTT,
                              autodetect->netCharBandwidth);
    return ok;
}

BOOL clientBandwidthMeasureResult(rdpAutoDetect *autodetect,
                                  RDP_TRANSPORT_TYPE transport, UINT16 responseType,
                                  UINT16 sequenceNumber, UINT32 timeDelta, UINT32 byteCount)
{
    auto *remote = autodetect && autodetect->context
        ? remoteContext(autodetect->context) : nullptr;
    const BOOL ok = remote && remote->originalClientBandwidthMeasureResult
        ? remote->originalClientBandwidthMeasureResult(
              autodetect, transport, responseType, sequenceNumber, timeDelta, byteCount)
        : TRUE;
    if (ok && timeDelta > 0) {
        const quint64 bandwidth = static_cast<quint64>(byteCount) * 8ULL / timeDelta;
        const auto bounded = static_cast<quint32>(
            std::min<quint64>(bandwidth, UINT32_MAX));
        autodetect->netCharBandwidth = bounded;
        publishNetworkMetrics(autodetect, autodetect->netCharAverageRTT, bounded);
    }
    return ok;
}

UINT graphicsEndFrame(RdpgfxClientContext *context,
                      const RDPGFX_END_FRAME_PDU *endFrame)
{
    if (!context || !context->custom)
        return CHANNEL_RC_BAD_CHANNEL;

    auto *gdi = static_cast<rdpGdi *>(context->custom);
    auto *remote = gdi && gdi->context ? remoteContext(gdi->context) : nullptr;
    if (!remote || remote->graphicsPipeline != context
        || !remote->originalGraphicsEndFrame)
        return CHANNEL_RC_BAD_CHANNEL;

    const UINT result = remote->originalGraphicsEndFrame(context, endFrame);
    if (result == CHANNEL_RC_OK && !remote->resizing && remote->owner) {
        remote->fallbackFrame.cancel();
        remote->owner->publishFrame(gdi, remote->attemptId);
    }
    return result;
}

UINT displayControlCaps(DispClientContext *context, UINT32, UINT32, UINT32)
{
    if (!context || !context->custom)
        return CHANNEL_RC_BAD_CHANNEL;

    auto *remote = static_cast<RemoteContext *>(context->custom);
    remote->displayControlActivated = true;
    if (!sendPendingDisplayLayout(remote)
        && remote->owner) {
        emit remote->owner->resizeFailed(
            remote->attemptId,
            QStringLiteral("无法向服务器发送远端显示设置请求"));
    }
    return CHANNEL_RC_OK;
}

QString errorFor(rdpContext *context)
{
    const auto code = freerdp_get_last_error(context);
    if (code == FREERDP_ERROR_PRE_CONNECT_FAILED) {
        return QStringLiteral(
            "FreeRDP 客户端通道初始化失败，请确认客户端组件安装完整");
    }
    const char *description = freerdp_get_last_error_string(code);
    if (description && *description)
        return QString::fromUtf8(description);
    return QStringLiteral("RDP 连接失败（错误码 0x%1）").arg(code, 8, 16, QLatin1Char('0'));
}

void clearSecret(QString &secret)
{
    if (!secret.isEmpty())
        secret.fill(QChar(u'\0'));
    secret.clear();
    secret.squeeze();
}

void clearSecret(QByteArray &secret)
{
    if (!secret.isEmpty())
        secret.fill('\0');
    secret.clear();
    secret.squeeze();
}

} // namespace

FreeRdpBackend::FreeRdpBackend(QObject *parent)
    : QObject(parent)
{
    m_inputWakeEvent = CreateEvent(nullptr, true, false, nullptr);
}

FreeRdpBackend::~FreeRdpBackend()
{
    requestWorkerStop();
    if (m_worker.joinable())
        m_worker.join();
    if (m_inputWakeEvent) {
        CloseHandle(m_inputWakeEvent);
        m_inputWakeEvent = nullptr;
    }
    clearLocalClipboard();
}

void FreeRdpBackend::connectTo(ConnectionRequest request, quint64 attemptId,
                               ClipboardPayload initialClipboard)
{
    requestWorkerStop();
    if (m_worker.joinable())
        m_worker.join();
    clearLocalClipboard();
    {
        std::lock_guard lock(m_clipboardMutex);
        m_localClipboardAttemptId = attemptId;
        m_localClipboard = std::move(initialClipboard);
    }
    {
        std::lock_guard lock(m_inputMutex);
        m_inputQueue.clear();
        if (m_inputWakeEvent)
            ResetEvent(m_inputWakeEvent);
    }
    {
        std::lock_guard lock(m_frameMutex);
        ++m_frameGeneration;
        m_latestFrame = {};
        m_latestFrameAttemptId = attemptId;
        m_frameNotificationPending = false;
    }
    m_running = true;
    m_inputAttemptId.store(attemptId, std::memory_order_release);
    m_stopRequested.store(false, std::memory_order_release);
    m_worker = std::thread([this, request = std::move(request), attemptId]() mutable {
        run(std::move(request), attemptId, WorkerStopToken(&m_stopRequested));
    });
}

void FreeRdpBackend::disconnectFromHost()
{
    requestWorkerStop();
    clearLocalClipboard();
}

void FreeRdpBackend::clearLocalClipboard()
{
    std::lock_guard lock(m_clipboardMutex);
    m_localClipboard.clear();
    m_localClipboardAttemptId = 0;
}

void FreeRdpBackend::requestWorkerStop()
{
    // Serialize the stop predicate with the certificate wait. Otherwise the
    // notification can be lost between testing the predicate and sleeping.
    {
        std::lock_guard lock(m_certificateMutex);
        m_stopRequested.store(true, std::memory_order_release);
    }
    m_certificateCondition.notify_all();
    {
        std::lock_guard lock(m_inputMutex);
        m_acceptingInput = false;
        m_inputAttemptId = 0;
        m_acceptingFrames = false;
        if (m_inputWakeEvent)
            SetEvent(m_inputWakeEvent);
    }
    {
        std::lock_guard lock(m_contextMutex);
        if (m_activeContext)
            freerdp_abort_connect_context(m_activeContext);
    }
}

void FreeRdpBackend::clearActiveContext(rdpContext *context)
{
    std::lock_guard lock(m_contextMutex);
    if (m_activeContext == context)
        m_activeContext = nullptr;
}

void FreeRdpBackend::answerCertificate(bool accept)
{
    {
        std::lock_guard lock(m_certificateMutex);
        m_certificateAnswer = accept;
    }
    m_certificateCondition.notify_all();
}

void FreeRdpBackend::enqueueInput(InputEvent event)
{
    std::lock_guard lock(m_inputMutex);
    if (!m_acceptingInput.load() || m_inputAttemptId.load() != event.attemptId)
        return;
    if (queueRdpInput(m_inputQueue, std::move(event), PTR_FLAGS_MOVE) && m_inputWakeEvent)
        SetEvent(m_inputWakeEvent);
}

void FreeRdpBackend::sendKey(int qtKey, bool pressed, bool autoRepeat,
                             const QString &text, const quint64 attemptId)
{
    if (!m_acceptingInput.load() || m_inputAttemptId.load() != attemptId)
        return;
    if (qtKey == Qt::Key_CapsLock && autoRepeat)
        return;
    InputEvent event;
    event.kind = InputKind::Key;
    event.qtKey = qtKey;
    event.pressed = pressed;
    event.autoRepeat = autoRepeat;
    event.text = text;
    event.attemptId = attemptId;
    enqueueInput(std::move(event));
}

void FreeRdpBackend::sendPointer(quint16 flags, quint16 x, quint16 y,
                                 const quint64 attemptId)
{
    if (!m_acceptingInput.load() || m_inputAttemptId.load() != attemptId)
        return;
    InputEvent event;
    event.kind = InputKind::Pointer;
    event.pointerFlags = flags;
    event.x = x;
    event.y = y;
    event.attemptId = attemptId;
    enqueueInput(std::move(event));
}

void FreeRdpBackend::notifyLocalFocusIn(const quint64 attemptId)
{
    if (!m_acceptingInput.load() || m_inputAttemptId.load() != attemptId)
        return;
    InputEvent event;
    event.kind = InputKind::Focus;
    event.attemptId = attemptId;
    enqueueInput(std::move(event));
}

bool FreeRdpBackend::activateInputSession(rdpInput *input, const quint64 attemptId)
{
    if (m_stopRequested.load())
        return false;
    m_toggleStates = 0;
    const bool focusRestored = restoreRdpInputFocusWith(input, m_toggleStates, m_focusInSender);
    std::lock_guard lock(m_inputMutex);
    if (m_stopRequested.load())
        return false;
    m_inputAttemptId.store(attemptId, std::memory_order_release);
    m_acceptingFrames = true;
    m_acceptingInput.store(true, std::memory_order_release);
    return focusRestored;
}

void FreeRdpBackend::requestResize(quint32 width, quint32 height,
                                   quint32 desktopScaleFactor, quint64 attemptId)
{
    if (!m_acceptingInput.load() || m_inputAttemptId.load() != attemptId)
        return;
    InputEvent event;
    event.kind = InputKind::Resize;
    event.width = std::clamp(width,
                             quint32(kMinimumRemoteFramebufferWidth),
                             quint32(kMaximumRemoteFramebufferDimension))
        & ~quint32(1);
    event.height = std::clamp(height,
                              quint32(kMinimumRemoteFramebufferHeight),
                              quint32(kMaximumRemoteFramebufferDimension));
    event.desktopScaleFactor = std::clamp(desktopScaleFactor, quint32(100), quint32(500));
    event.attemptId = attemptId;
    enqueueInput(std::move(event));
}

void FreeRdpBackend::setLocalClipboard(ClipboardPayload payload, const quint64 attemptId)
{
    {
        std::lock_guard lock(m_clipboardMutex);
        if (!attemptId || m_inputAttemptId.load() != attemptId)
            return;
        m_localClipboard.clear();
        m_localClipboard = std::move(payload);
        m_localClipboardAttemptId = attemptId;
    }
    if (!m_acceptingInput.load())
        return;
    InputEvent event;
    event.kind = InputKind::Clipboard;
    event.attemptId = attemptId;
    enqueueInput(std::move(event));
}

std::optional<ClipboardPayload> FreeRdpBackend::localClipboard(const quint64 attemptId)
{
    std::lock_guard lock(m_clipboardMutex);
    if (attemptId != m_localClipboardAttemptId)
        return std::nullopt;
    return m_localClipboard;
}

QImage FreeRdpBackend::takeLatestFrame(quint64 attemptId)
{
    std::lock_guard lock(m_frameMutex);
    if (m_latestFrameAttemptId != attemptId)
        return {};

    QImage frame = std::move(m_latestFrame);
    m_frameNotificationPending = false;
    return frame;
}

void FreeRdpBackend::run(ConnectionRequest request, quint64 attemptId,
                         WorkerStopToken stopToken)
{
    m_pasteGate.reset();
    m_deferredPasteInput.clear();
    if (!initializeFreeRdpClientChannels()) {
        clearSecret(request.password);
        finishWorker(attemptId, QStringLiteral("无法注册 FreeRDP 客户端通道组件"));
        return;
    }

    std::unique_ptr<freerdp, decltype(&freerdp_free)> instance(freerdp_new(), freerdp_free);
    if (!instance) {
        clearSecret(request.password);
        finishWorker(attemptId, QStringLiteral("无法创建 FreeRDP 客户端实例"));
        return;
    }

    instance->ContextSize = sizeof(RemoteContext);
    instance->ContextNew = &initializeRemoteContext;
    instance->ContextFree = &freeRemoteContext;
    instance->PreConnect = &FreeRdpBackend::preConnect;
    instance->PostConnect = &FreeRdpBackend::postConnect;
    instance->PostDisconnect = &FreeRdpBackend::postDisconnect;
    instance->PostFinalDisconnect = &FreeRdpBackend::postFinalDisconnect;
    instance->VerifyX509Certificate = &FreeRdpBackend::verifyCertificate;
    instance->RetryDialog = &FreeRdpBackend::reconnectRetryDialog;
    instance->LoadChannels = &loadChannels;

    if (!freerdp_context_new(instance.get())) {
        clearSecret(request.password);
        finishWorker(attemptId, QStringLiteral("无法初始化 FreeRDP 上下文"));
        return;
    }

    rdpContext *context = instance->context;
    RemoteContext *remote = remoteContext(context);
    remote->owner = this;
    remote->stopToken = &stopToken;
    remote->attemptId = attemptId;
    remote->displayLayoutGate.initialize({request.width, request.height,
                                          request.desktopScaleFactor});
    {
        std::lock_guard lock(m_contextMutex);
        m_activeContext = context;
    }

    remote->channelConnectedSubscribed =
        PubSub_SubscribeChannelConnected(context->pubSub, &channelConnected) >= 0;
    if (remote->channelConnectedSubscribed) {
        remote->channelDisconnectedSubscribed =
            PubSub_SubscribeChannelDisconnected(context->pubSub, &channelDisconnected) >= 0;
    }
    if (!remote->channelConnectedSubscribed || !remote->channelDisconnectedSubscribed) {
        unsubscribeDisplayEvents(remote);
        clearActiveContext(context);
        clearSecret(request.password);
        freerdp_context_free(instance.get());
        finishWorker(attemptId, QStringLiteral("无法初始化远端显示控制通道"));
        return;
    }

    const QByteArray host = request.host.trimmed().toUtf8();
    const QByteArray username = request.username.toUtf8();
    QByteArray password = request.password.toUtf8();
    const QByteArray domain = request.domain.toUtf8();
    rdpSettings *settings = context->settings;

    bool settingsOk = true;
    settingsOk &= freerdp_settings_set_string(settings, FreeRDP_ServerHostname, host.constData());
    settingsOk &= freerdp_settings_set_uint32(settings, FreeRDP_ServerPort, request.port);
    settingsOk &= freerdp_settings_set_string(settings, FreeRDP_Username, username.constData());
    settingsOk &= freerdp_settings_set_string(settings, FreeRDP_Password, password.constData());
    clearSecret(password);
    clearSecret(request.password);
    if (!domain.isEmpty())
        settingsOk &= freerdp_settings_set_string(settings, FreeRDP_Domain, domain.constData());
    settingsOk &= freerdp_settings_set_uint32(settings, FreeRDP_DesktopWidth, request.width);
    settingsOk &= freerdp_settings_set_uint32(settings, FreeRDP_DesktopHeight, request.height);
    settingsOk &= freerdp_settings_set_uint32(settings, FreeRDP_DesktopScaleFactor,
                                               request.desktopScaleFactor);
    settingsOk &= freerdp_settings_set_uint32(settings, FreeRDP_DeviceScaleFactor, 100);
    settingsOk &= freerdp_settings_set_uint64(
        settings, FreeRDP_MonitorOverrideFlags,
        freerdp_settings_get_uint64(settings, FreeRDP_MonitorOverrideFlags)
            | FREERDP_MONITOR_OVERRIDE_DESKTOP_SCALE
            | FREERDP_MONITOR_OVERRIDE_DEVICE_SCALE);
    settingsOk &= freerdp_settings_set_uint32(settings, FreeRDP_ColorDepth, 32);
    settingsOk &= freerdp_set_connection_type(settings, CONNECTION_TYPE_AUTODETECT);
    settingsOk &= freerdp_settings_set_bool(settings, FreeRDP_DesktopResize, true);
    settingsOk &= freerdp_settings_set_bool(settings, FreeRDP_SupportDisplayControl, true);
    settingsOk &= freerdp_settings_set_bool(settings, FreeRDP_DynamicResolutionUpdate, true);
    settingsOk &= freerdp_settings_set_bool(settings, FreeRDP_NlaSecurity, true);
    settingsOk &= freerdp_settings_set_bool(settings, FreeRDP_TlsSecurity, true);
    settingsOk &= freerdp_settings_set_bool(settings, FreeRDP_RdpSecurity, true);
    settingsOk &= freerdp_settings_set_bool(settings, FreeRDP_NegotiateSecurityLayer, true);
    settingsOk &= freerdp_settings_set_bool(settings, FreeRDP_IgnoreCertificate, false);
    settingsOk &= freerdp_settings_set_bool(settings, FreeRDP_EnableWindowsKey, true);
    settingsOk &= freerdp_settings_set_bool(settings, FreeRDP_AutoReconnectionEnabled, true);
    settingsOk &= freerdp_settings_set_bool(settings, FreeRDP_RedirectClipboard, true);
    settingsOk &= freerdp_settings_set_uint32(
        settings, FreeRDP_ClipboardFeatureMask,
        rdpClipboardFeatureMask);
    settingsOk &= freerdp_settings_set_uint32(
        settings, FreeRDP_AutoReconnectMaxRetries,
        ReconnectPolicy::maximumAttempts);

    if (!settingsOk || !freerdp_settings_are_valid(settings)) {
        unsubscribeDisplayEvents(remote);
        clearActiveContext(context);
        freerdp_context_free(instance.get());
        finishWorker(attemptId, QStringLiteral("RDP 连接参数无效"));
        return;
    }

    if (rdpAutoDetect *autodetect = autodetect_get(context)) {
        remote->originalNetworkCharacteristicsResult = autodetect->NetworkCharacteristicsResult;
        remote->originalNetworkCharacteristicsSync = autodetect->NetworkCharacteristicsSync;
        remote->originalBandwidthMeasureResults = autodetect->BandwidthMeasureResults;
        remote->originalRttMeasureResponse = autodetect->RTTMeasureResponse;
        remote->originalClientBandwidthMeasureResult = autodetect->ClientBandwidthMeasureResult;
        autodetect->NetworkCharacteristicsResult = &networkCharacteristicsResult;
        autodetect->NetworkCharacteristicsSync = &networkCharacteristicsSync;
        autodetect->BandwidthMeasureResults = &bandwidthMeasureResults;
        autodetect->RTTMeasureResponse = &rttMeasureResponse;
        autodetect->ClientBandwidthMeasureResult = &clientBandwidthMeasureResult;
    }

    const bool connectAttempted = !stopToken.stop_requested();
    const bool connectionEstablished = connectAttempted && freerdp_connect(instance.get());
    if (!connectionEstablished || stopToken.stop_requested()) {
        const bool cancelled = stopToken.stop_requested();
        const QString error = cancelled ? QString() : errorFor(context);
        clearActiveContext(context);
        if (connectAttempted)
            freerdp_disconnect(instance.get());
        else
            unsubscribeDisplayEvents(remote);
        freerdp_context_free(instance.get());
        finishWorker(attemptId, error);
        return;
    }

    if (!activateInputSession(context->input, attemptId))
        qCWarning(rdpPerformanceLog) << "Failed to restore RDP input focus after connection";
    if (!stopToken.stop_requested())
        emit connected(attemptId);

    QString loopFailure;
    std::array<HANDLE, 64> handles{};
    while (!stopToken.stop_requested() && !freerdp_shall_disconnect_context(context)) {
        processInput(context);
        if (stopToken.stop_requested())
            break;
        flushFallbackFrame(context);
        const size_t rdpHandleCapacity = handles.size() - (m_inputWakeEvent ? 1 : 0);
        const DWORD rdpHandleCount = freerdp_get_event_handles(
            context, handles.data(), rdpHandleCapacity);
        if (rdpHandleCount == 0 || rdpHandleCount > rdpHandleCapacity) {
            loopFailure = QStringLiteral("FreeRDP 事件循环不可用");
            break;
        }

        DWORD waitHandleCount = rdpHandleCount;
        if (m_inputWakeEvent)
            handles[waitHandleCount++] = m_inputWakeEvent;

        const DWORD defaultTimeout = m_inputWakeEvent ? INFINITE : 20;
        const DWORD pasteWaitTimeout = m_pasteGate.waiting() ? 20 : INFINITE;
        const DWORD waitTimeout = std::min({defaultTimeout, fallbackWaitTimeout(remote),
                                            pasteWaitTimeout});
        const DWORD status = WaitForMultipleObjects(
            waitHandleCount, handles.data(), false, waitTimeout);
        if (stopToken.stop_requested())
            break;
        if (status == WAIT_FAILED) {
            loopFailure = QStringLiteral("等待 RDP 网络事件失败");
            break;
        }
        if (!freerdp_check_event_handles(context)) {
            if (stopToken.stop_requested())
                break;

            m_acceptingInput = false;
            m_acceptingFrames = false;
            ++m_frameGeneration;
            clearPendingIoForReconnect(attemptId);
            remote->frameBoundary.reset();
            remote->fallbackFrame.cancel();
            remote->resizing = false;
            remote->reconnectAttempts = 0;

            if (client_auto_reconnect_ex(instance.get(), &FreeRdpBackend::reconnectWait)) {
                if (stopToken.stop_requested())
                    break;
                remote->frameBoundary.reset();
                remote->fallbackFrame.cancel();
                if (!activateInputSession(context->input, attemptId)) {
                    qCWarning(rdpPerformanceLog)
                        << "Failed to restore RDP input focus after automatic reconnect";
                }
                if (stopToken.stop_requested())
                    break;
                qCInfo(rdpPerformanceLog) << "FreeRDP automatic reconnect succeeded";
                emit reconnected(attemptId);
                continue;
            }

            if (!stopToken.stop_requested()) {
                loopFailure = remote->reconnectAttempts > 0
                    ? QStringLiteral("网络连接已中断，%1 次自动重连均未成功")
                          .arg(remote->reconnectAttempts)
                    : errorFor(context);
                if (remote->reconnectAttempts > 0)
                    qCWarning(rdpPerformanceLog) << loopFailure;
            }
            break;
        }
        flushFallbackFrame(context);
    }

    m_acceptingInput = false;
    m_inputAttemptId.store(0, std::memory_order_release);
    m_acceptingFrames = false;
    clearActiveContext(context);
    freerdp_disconnect(instance.get());
    freerdp_context_free(instance.get());
    finishWorker(attemptId, loopFailure);
}

void FreeRdpBackend::finishWorker(const quint64 attemptId, const QString &error)
{
    m_acceptingFrames = false;
    {
        std::lock_guard lock(m_inputMutex);
        m_acceptingInput = false;
        m_inputAttemptId = 0;
        m_inputQueue.clear();
    }
    m_deferredPasteInput.clear();
    m_pasteGate.reset();
    clearLocalClipboard();
    QImage retired;
    {
        std::lock_guard lock(m_frameMutex);
        ++m_frameGeneration;
        retired.swap(m_latestFrame);
        m_frameNotificationPending = false;
    }
    m_framePool.clear();
    retired = {};
    m_running = false;
    if (!m_stopRequested.load() && !error.isEmpty())
        emit failed(attemptId, error);
    emit disconnected(attemptId);
}

void FreeRdpBackend::clearPendingIoForReconnect(const quint64 attemptId)
{
    m_framePool.clear();
    m_pasteGate.reset();
    m_deferredPasteInput.clear();
    {
        std::lock_guard lock(m_contextMutex);
        if (m_activeContext) {
            if (auto *remote = remoteContext(m_activeContext);
                remote && remote->attemptId == attemptId) {
                remote->displayLayoutGate.resetTransport();
            }
        }
    }
    {
        std::lock_guard lock(m_inputMutex);
        m_inputQueue.clear();
        if (m_inputWakeEvent)
            ResetEvent(m_inputWakeEvent);
    }
    {
        std::lock_guard lock(m_frameMutex);
        if (m_latestFrameAttemptId == attemptId) {
            m_latestFrame = {};
            m_frameNotificationPending = false;
        }
    }
    clearLocalClipboard();
    {
        std::lock_guard lock(m_clipboardMutex);
        m_localClipboardAttemptId = attemptId;
    }
}

void FreeRdpBackend::processInput(rdpContext *context)
{
    std::deque<InputEvent> events;
    {
        std::lock_guard lock(m_inputMutex);
        events.swap(m_inputQueue);
        if (m_inputWakeEvent)
            ResetEvent(m_inputWakeEvent);
    }

    auto *remote = remoteContext(context);
    const auto now = RdpClipboardPasteGate::Clock::now();
    if (m_pasteGate.releaseIfReady(remote->clipboardFormatListsOutstanding > 0, now)) {
        for (auto &deferred : m_deferredPasteInput)
            deferred.bypassPasteGate = true;
        events.insert(events.begin(), std::make_move_iterator(m_deferredPasteInput.begin()),
                      std::make_move_iterator(m_deferredPasteInput.end()));
        m_deferredPasteInput.clear();
    }
    for (const auto &event : events) {
        if (m_stopRequested.load())
            break;
        if (event.attemptId != remote->attemptId)
            continue;
        if (event.kind == InputKind::Key && !event.bypassPasteGate)
            m_pasteGate.noteKey(event.qtKey, event.pressed,
                                remote->clipboardFormatListsOutstanding > 0, now);
        if (event.kind != InputKind::Clipboard && !event.bypassPasteGate
            && m_pasteGate.waiting()) {
            appendRdpInput(m_deferredPasteInput, event, PTR_FLAGS_MOVE);
            continue;
        }
        if (event.kind == InputKind::Focus) {
            if (!restoreRdpInputFocusWith(context->input, m_toggleStates, m_focusInSender))
                qCWarning(rdpPerformanceLog) << "Failed to synchronize RDP input focus";
            continue;
        }
        if (event.kind == InputKind::Clipboard) {
            (void)sendClipboardFormatList(remote);
            continue;
        }
        if (event.kind == InputKind::Resize) {
            remote->displayLayoutGate.request({event.width, event.height,
                                               event.desktopScaleFactor});
            if (remote->displayControlActivated
                && !sendPendingDisplayLayout(remote)) {
                emit resizeFailed(event.attemptId,
                                  QStringLiteral("无法向服务器发送远端显示设置请求"));
            }
            continue;
        }
        if (event.kind == InputKind::Pointer) {
            freerdp_input_send_mouse_event(context->input, event.pointerFlags, event.x, event.y);
            continue;
        }

        const quint32 scanCode = scanCodeForQtKey(event.qtKey);
        if (scanCode != RDP_SCANCODE_UNKNOWN) {
            const bool sent = freerdp_input_send_keyboard_event_ex(
                context->input, event.pressed, event.autoRepeat, scanCode);
            if (sent && scanCode == RDP_SCANCODE_CAPSLOCK && event.pressed)
                m_toggleStates ^= KBD_SYNC_CAPS_LOCK;
        } else if (event.pressed && !event.text.isEmpty()) {
            for (const QChar character : event.text) {
                freerdp_input_send_unicode_keyboard_event(context->input, KBD_FLAGS_DOWN,
                                                          character.unicode());
                freerdp_input_send_unicode_keyboard_event(context->input, KBD_FLAGS_RELEASE,
                                                          character.unicode());
            }
        }
    }
}

void FreeRdpBackend::publishFrame(rdpGdi *gdi, quint64 attemptId, bool usePaintDamage)
{
    if (!m_acceptingFrames.load() || !gdi || !gdi->primary_buffer
        || gdi->width <= 0 || gdi->height <= 0)
        return;

    const quint64 generation = m_frameGeneration.load();

    const QImage view(gdi->primary_buffer, gdi->width, gdi->height, gdi->stride,
                      QImage::Format_ARGB32);
    const bool diagnosticsEnabled = qEnvironmentVariableIsSet("REMOTE_PERF_DIAGNOSTICS");
    FallbackFrameCoalescer::TimePoint copyStarted{};
    if (diagnosticsEnabled)
        copyStarted = FallbackFrameCoalescer::Clock::now();
    qsizetype copiedBytes = 0;
    QImage copiedFrame = m_framePool.copy(view, usePaintDamage, &copiedBytes);
    if (copiedFrame.isNull())
        return;

    if (diagnosticsEnabled) {
        const auto copyFinished = FallbackFrameCoalescer::Clock::now();
        static thread_local FrameCopyDiagnostics diagnostics;
        diagnostics.copyTime += copyFinished - copyStarted;
        diagnostics.copiedBytes += static_cast<quint64>(copiedBytes);
        ++diagnostics.publishedFrames;
        const auto elapsed = copyFinished - diagnostics.intervalStart;
        if (elapsed >= std::chrono::seconds{2}) {
            const auto *diagnosticRemote = gdi->context
                ? remoteContext(gdi->context) : nullptr;
            const double elapsedSeconds = std::chrono::duration<double>(elapsed).count();
            const double averageCopyMs = diagnostics.publishedFrames > 0
                ? std::chrono::duration<double, std::milli>(diagnostics.copyTime).count()
                    / static_cast<double>(diagnostics.publishedFrames)
                : 0.0;
            qCInfo(rdpPerformanceLog).nospace()
                << "frames=" << diagnostics.publishedFrames
                << " fps=" << diagnostics.publishedFrames / elapsedSeconds
                << " source="
                << (diagnosticRemote && diagnosticRemote->graphicsPipelineActive
                        ? "rdpgfx" : "legacy-gdi")
                << " avgCopyMs=" << averageCopyMs
                << " copiedMiBPerSecond="
                << diagnostics.copiedBytes / elapsedSeconds / (1024.0 * 1024.0)
                << " size=" << copiedFrame.width() << 'x' << copiedFrame.height();
            diagnostics = {};
            diagnostics.intervalStart = copyFinished;
        }
    }

    bool notify = false;
    {
        std::lock_guard lock(m_frameMutex);
        if (!m_acceptingFrames.load() || generation != m_frameGeneration.load())
            return;
        // Release the superseded image outside the mailbox lock.
        m_latestFrame.swap(copiedFrame);
        m_latestFrameAttemptId = attemptId;
        if (!m_frameNotificationPending) {
            m_frameNotificationPending = true;
            notify = true;
        }
    }
    if (notify)
        emit frameAvailable(attemptId);
}

void FreeRdpBackend::resetPublishedFrame(const quint64 attemptId,
                                         const quint32 width,
                                         const quint32 height)
{
    {
        std::lock_guard lock(m_frameMutex);
        m_latestFrame = {};
        m_latestFrameAttemptId = attemptId;
        m_frameNotificationPending = false;
    }
    m_framePool.clear();
    emit framebufferReset(attemptId, width, height);
}

void FreeRdpBackend::flushFallbackFrame(rdpContext *context)
{
    auto *remote = remoteContext(context);
    if (!remote || remote->resizing || remote->graphicsPipelineActive
        || remote->frameBoundary.markerActive())
        return;
    if (remote->fallbackFrame.consumeIfDue(FallbackFrameCoalescer::Clock::now()))
        publishFrame(context->gdi, remote->attemptId, true);
}

int FreeRdpBackend::waitForCertificate(const QByteArray &certificate, const QString &host,
                                       const quint16 port, bool changed, quint64 attemptId,
                                       WorkerStopToken stopToken)
{
    const QByteArray digest = QCryptographicHash::hash(certificate, QCryptographicHash::Sha256);
    const QString fingerprint = QString::fromLatin1(digest.toHex(':')).toUpper();
    {
        std::lock_guard lock(m_certificateMutex);
        if (stopToken.stop_requested())
            return 0;
        m_certificateAnswer.reset();
    }
    emit certificateRequested(attemptId, host, port, fingerprint, changed);

    std::unique_lock lock(m_certificateMutex);
    m_certificateCondition.wait(lock, [&] {
        return m_certificateAnswer.has_value() || stopToken.stop_requested();
    });
    if (stopToken.stop_requested() || !m_certificateAnswer.value_or(false))
        return 0;
    // Keep FreeRDP's own file store untouched. The controller pins the public
    // SHA-256 fingerprint by normalized endpoint and can auto-answer later.
    return 2;
}

int FreeRdpBackend::preConnect(freerdp *instance)
{
    if (!instance || !instance->context || !instance->context->settings)
        return false;
    const auto *remote = remoteContext(instance);
    return remote && remote->stopToken && !remote->stopToken->stop_requested();
}

int FreeRdpBackend::postConnect(freerdp *instance)
{
    if (!gdi_init(instance, PIXEL_FORMAT_BGRA32))
        return false;

    auto *context = remoteContext(instance);
    context->originalDesktopResize = instance->context->update->DesktopResize;
    instance->context->update->DesktopResize = &FreeRdpBackend::desktopResize;
    context->originalEndPaint = instance->context->update->EndPaint;
    instance->context->update->EndPaint = &FreeRdpBackend::endPaint;
    context->originalSurfaceFrameMarker = instance->context->update->SurfaceFrameMarker;
    instance->context->update->SurfaceFrameMarker = &FreeRdpBackend::surfaceFrameMarker;
    if (instance->context->update->altsec) {
        context->originalFrameMarker = instance->context->update->altsec->FrameMarker;
        instance->context->update->altsec->FrameMarker = &FreeRdpBackend::frameMarker;
    }
    if (instance->context->graphics) {
        rdpPointer pointer{};
        pointer.size = sizeof(QtRdpPointer);
        pointer.New = &pointerNew;
        pointer.Free = &pointerFree;
        pointer.Set = &pointerSet;
        pointer.SetNull = &pointerSetNull;
        pointer.SetDefault = &pointerSetDefault;
        pointer.SetPosition = &pointerSetPosition;
        graphics_register_pointer(instance->context->graphics, &pointer);
    }
    return true;
}

void FreeRdpBackend::postDisconnect(freerdp *instance)
{
    if (!instance || !instance->context)
        return;
    auto *remote = remoteContext(instance);
    detachDisplayControl(remote);
    detachGraphicsPipeline(remote);
    detachClipboard(remote);
    if (remote->owner)
        remote->owner->clearLocalClipboard();
    if (instance->context->gdi)
        gdi_free(instance);
}

void FreeRdpBackend::postFinalDisconnect(freerdp *instance)
{
    if (!instance || !instance->context)
        return;
    unsubscribeDisplayEvents(remoteContext(instance));
}

SSIZE_T FreeRdpBackend::reconnectRetryDialog(freerdp *instance, const char *what,
                                             const size_t currentAttempt, void *)
{
    if (!instance || !instance->context || !what
        || std::strcmp(what, "connection") != 0) {
        return -1;
    }

    auto *remote = remoteContext(instance);
    if (!remote || !remote->owner || !remote->stopToken
        || remote->stopToken->stop_requested()
        || currentAttempt >= ReconnectPolicy::maximumAttempts) {
        return -1;
    }

    remote->reconnectAttempts = static_cast<quint32>(currentAttempt + 1);
    qCInfo(rdpPerformanceLog).nospace()
        << "FreeRDP automatic reconnect attempt " << remote->reconnectAttempts
        << '/' << ReconnectPolicy::maximumAttempts;
    emit remote->owner->reconnecting(
        remote->attemptId, remote->reconnectAttempts,
        ReconnectPolicy::maximumAttempts);
    return static_cast<SSIZE_T>(
        ReconnectPolicy::delayAfterFailure(remote->reconnectAttempts - 1).count());
}

int FreeRdpBackend::reconnectWait(freerdp *instance)
{
    if (!instance || !instance->context)
        return false;
    const auto *remote = remoteContext(instance);
    return remote && remote->stopToken && !remote->stopToken->stop_requested();
}

int FreeRdpBackend::desktopResize(rdpContext *context)
{
    auto *remote = remoteContext(context);
    if (!remote || !context || !context->gdi || !context->settings)
        return false;

    // gdi_init() registers drawing callbacks but intentionally leaves
    // DesktopResize to the client. RDPEDISP reactivation updates the settings;
    // rebuild the software GDI primary surface before any new-size updates are
    // decoded, otherwise Qt keeps receiving the old framebuffer dimensions.
    const quint32 width = freerdp_settings_get_uint32(
        context->settings, FreeRDP_DesktopWidth);
    const quint32 height = freerdp_settings_get_uint32(
        context->settings, FreeRDP_DesktopHeight);
    if (width < kMinimumRemoteFramebufferWidth
        || height < kMinimumRemoteFramebufferHeight
        || width > kMaximumRemoteFramebufferDimension
        || height > kMaximumRemoteFramebufferDimension)
        return false;

    remote->resizing = true;
    remote->frameBoundary.reset();
    remote->fallbackFrame.cancel();

    bool resized = !remote->originalDesktopResize
        || remote->originalDesktopResize(context);
    if (resized
        && (context->gdi->width != static_cast<qint32>(width)
            || context->gdi->height != static_cast<qint32>(height))) {
        resized = gdi_resize(context->gdi, width, height);
    }

    remote->frameBoundary.reset();
    remote->resizing = false;
    if (resized) {
        const quint32 scale = freerdp_settings_get_uint32(
            context->settings, FreeRDP_DesktopScaleFactor);
        remote->displayLayoutGate.markApplied({width, height, scale});
    }
    if (remote->owner) {
        if (resized) {
            remote->owner->resetPublishedFrame(remote->attemptId, width, height);
        } else {
            emit remote->owner->resizeFailed(
                remote->attemptId,
                QStringLiteral("无法重建远端画面缓冲区"));
        }
    }
    return resized;
}

int FreeRdpBackend::endPaint(rdpContext *context)
{
    auto *remote = remoteContext(context);
    const bool dirty = hasInvalidRegion(context);
    // Read the bounding region before the original callback can reset it.
    // Only unmarked GDI fallback publications opt into incremental copying.
    if (dirty && remote->owner && !remote->resizing && !remote->graphicsPipelineActive) {
        const auto *region = context->gdi->primary->hdc->hwnd->invalid;
        QRect damage;
        if (region && !region->null && region->x >= 0 && region->y >= 0
            && region->w > 0 && region->h > 0
            && qint64(region->x) + region->w <= context->gdi->width
            && qint64(region->y) + region->h <= context->gdi->height) {
            damage = QRect(region->x, region->y, region->w, region->h);
        }
        remote->owner->m_framePool.noteDamage(damage);
    }
    const int result = remote->originalEndPaint ? remote->originalEndPaint(context) : true;
    if (remote->resizing || remote->graphicsPipelineActive)
        return result;
    if (remote->frameBoundary.onEndPaint(result, dirty))
        remote->fallbackFrame.schedule(FallbackFrameCoalescer::Clock::now());
    return result;
}

int FreeRdpBackend::surfaceFrameMarker(rdpContext *context,
                                       const SURFACE_FRAME_MARKER *marker)
{
    auto *remote = remoteContext(context);
    const int result = remote->originalSurfaceFrameMarker
        ? remote->originalSurfaceFrameMarker(context, marker) : true;
    if (!marker || remote->resizing || remote->graphicsPipelineActive)
        return result;

    FrameBoundaryTracker::MarkerAction action;
    if (marker->frameAction == SURFACECMD_FRAMEACTION_BEGIN) {
        action = FrameBoundaryTracker::MarkerAction::Begin;
    } else if (marker->frameAction == SURFACECMD_FRAMEACTION_END) {
        action = FrameBoundaryTracker::MarkerAction::End;
    } else {
        return result;
    }

    if (remote->frameBoundary.onMarker(FrameBoundaryTracker::MarkerSource::Surface,
                                       action, result, hasInvalidRegion(context))
        && remote->owner) {
        remote->fallbackFrame.cancel();
        remote->owner->publishFrame(context->gdi, remote->attemptId);
    }
    return result;
}

int FreeRdpBackend::frameMarker(rdpContext *context, const FRAME_MARKER_ORDER *marker)
{
    auto *remote = remoteContext(context);
    const int result = remote->originalFrameMarker
        ? remote->originalFrameMarker(context, marker) : true;
    if (!marker || remote->resizing || remote->graphicsPipelineActive)
        return result;

    FrameBoundaryTracker::MarkerAction action;
    if (marker->action == FRAME_START) {
        action = FrameBoundaryTracker::MarkerAction::Begin;
    } else if (marker->action == FRAME_END) {
        action = FrameBoundaryTracker::MarkerAction::End;
    } else {
        return result;
    }

    if (remote->frameBoundary.onMarker(FrameBoundaryTracker::MarkerSource::AltSec,
                                       action, result, hasInvalidRegion(context))
        && remote->owner) {
        remote->fallbackFrame.cancel();
        remote->owner->publishFrame(context->gdi, remote->attemptId);
    }
    return result;
}

int FreeRdpBackend::verifyCertificate(freerdp *instance, const unsigned char *data, size_t length,
                                      const char *hostname, const quint16 port, DWORD flags)
{
    auto *context = remoteContext(instance);
    if (!context || !context->owner || !context->stopToken)
        return 0;
    return context->owner->waitForCertificate(
        QByteArray(reinterpret_cast<const char *>(data), static_cast<qsizetype>(length)),
        QString::fromUtf8(hostname ? hostname : ""), port,
        (flags & VERIFY_CERT_FLAG_CHANGED) != 0, context->attemptId, *context->stopToken);
}

quint32 FreeRdpBackend::scanCodeForQtKey(int key)
{
    if (key >= Qt::Key_A && key <= Qt::Key_Z) {
        static constexpr std::array<quint32, 26> letters = {
            RDP_SCANCODE_KEY_A, RDP_SCANCODE_KEY_B, RDP_SCANCODE_KEY_C, RDP_SCANCODE_KEY_D,
            RDP_SCANCODE_KEY_E, RDP_SCANCODE_KEY_F, RDP_SCANCODE_KEY_G, RDP_SCANCODE_KEY_H,
            RDP_SCANCODE_KEY_I, RDP_SCANCODE_KEY_J, RDP_SCANCODE_KEY_K, RDP_SCANCODE_KEY_L,
            RDP_SCANCODE_KEY_M, RDP_SCANCODE_KEY_N, RDP_SCANCODE_KEY_O, RDP_SCANCODE_KEY_P,
            RDP_SCANCODE_KEY_Q, RDP_SCANCODE_KEY_R, RDP_SCANCODE_KEY_S, RDP_SCANCODE_KEY_T,
            RDP_SCANCODE_KEY_U, RDP_SCANCODE_KEY_V, RDP_SCANCODE_KEY_W, RDP_SCANCODE_KEY_X,
            RDP_SCANCODE_KEY_Y, RDP_SCANCODE_KEY_Z};
        return letters.at(static_cast<size_t>(key - Qt::Key_A));
    }
    if (key >= Qt::Key_0 && key <= Qt::Key_9) {
        static constexpr std::array<quint32, 10> digits = {
            RDP_SCANCODE_KEY_0, RDP_SCANCODE_KEY_1, RDP_SCANCODE_KEY_2, RDP_SCANCODE_KEY_3,
            RDP_SCANCODE_KEY_4, RDP_SCANCODE_KEY_5, RDP_SCANCODE_KEY_6, RDP_SCANCODE_KEY_7,
            RDP_SCANCODE_KEY_8, RDP_SCANCODE_KEY_9};
        return digits.at(static_cast<size_t>(key - Qt::Key_0));
    }

    switch (key) {
    case Qt::Key_CapsLock: return RDP_SCANCODE_CAPSLOCK;
    case Qt::Key_Escape: return RDP_SCANCODE_ESCAPE;
    case Qt::Key_Tab: return RDP_SCANCODE_TAB;
    case Qt::Key_Backspace: return RDP_SCANCODE_BACKSPACE;
    case Qt::Key_Return: case Qt::Key_Enter: return RDP_SCANCODE_RETURN;
    case Qt::Key_Space: return RDP_SCANCODE_SPACE;
    case Qt::Key_Control: return RDP_SCANCODE_LCONTROL;
    case Qt::Key_Shift: return RDP_SCANCODE_LSHIFT;
    case Qt::Key_Alt: return RDP_SCANCODE_LMENU;
    case Qt::Key_Meta:
    case Qt::Key_Super_L: return RDP_SCANCODE_LWIN;
    case Qt::Key_Super_R: return RDP_SCANCODE_RWIN;
    case Qt::Key_Left: return RDP_SCANCODE_LEFT;
    case Qt::Key_Right: return RDP_SCANCODE_RIGHT;
    case Qt::Key_Up: return RDP_SCANCODE_UP;
    case Qt::Key_Down: return RDP_SCANCODE_DOWN;
    case Qt::Key_Home: return RDP_SCANCODE_HOME;
    case Qt::Key_End: return RDP_SCANCODE_END;
    case Qt::Key_PageUp: return RDP_SCANCODE_PRIOR;
    case Qt::Key_PageDown: return RDP_SCANCODE_NEXT;
    case Qt::Key_Insert: return RDP_SCANCODE_INSERT;
    case Qt::Key_Delete: return RDP_SCANCODE_DELETE;
    case Qt::Key_F1: return RDP_SCANCODE_F1;
    case Qt::Key_F2: return RDP_SCANCODE_F2;
    case Qt::Key_F3: return RDP_SCANCODE_F3;
    case Qt::Key_F4: return RDP_SCANCODE_F4;
    case Qt::Key_F5: return RDP_SCANCODE_F5;
    case Qt::Key_F6: return RDP_SCANCODE_F6;
    case Qt::Key_F7: return RDP_SCANCODE_F7;
    case Qt::Key_F8: return RDP_SCANCODE_F8;
    case Qt::Key_F9: return RDP_SCANCODE_F9;
    case Qt::Key_F10: return RDP_SCANCODE_F10;
    case Qt::Key_F11: return RDP_SCANCODE_F11;
    case Qt::Key_F12: return RDP_SCANCODE_F12;
    default: return RDP_SCANCODE_UNKNOWN;
    }
}

} // namespace remote
