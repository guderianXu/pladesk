#include "rdp/FreeRdpClientBootstrap.h"

#include <QTest>

extern "C" {
#include <freerdp/addin.h>
#include <freerdp/channels/rdpdr.h>
#include <freerdp/client/channels.h>
}

class FreeRdpClientBootstrapTest final : public QObject {
    Q_OBJECT

private slots:
    void registersBuiltInChannelProvider();
    void registrationIsIdempotent();
};

void FreeRdpClientBootstrapTest::registersBuiltInChannelProvider()
{
    QVERIFY(remote::initializeFreeRdpClientChannels());
    QVERIFY(freerdp_get_current_addin_provider()
            == &freerdp_channels_load_static_addin_entry);

    const auto rdpdrEntry = freerdp_load_channel_addin_entry(
        RDPDR_SVC_CHANNEL_NAME, nullptr, nullptr,
        FREERDP_ADDIN_CHANNEL_STATIC | FREERDP_ADDIN_CHANNEL_ENTRYEX);
    QVERIFY2(rdpdrEntry != nullptr,
             "The built-in rdpdr entry must be available before LoadChannels runs");
}

void FreeRdpClientBootstrapTest::registrationIsIdempotent()
{
    QVERIFY(remote::initializeFreeRdpClientChannels());
    QVERIFY(remote::initializeFreeRdpClientChannels());
    QVERIFY(freerdp_get_current_addin_provider()
            == &freerdp_channels_load_static_addin_entry);
}

QTEST_GUILESS_MAIN(FreeRdpClientBootstrapTest)
#include "tst_freerdpclientbootstrap.moc"
