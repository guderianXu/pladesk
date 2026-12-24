#include "ui/ApplicationIcon.h"

#include <QImage>
#include <QTest>

class ApplicationIconTest final : public QObject {
    Q_OBJECT

private slots:
    void exposesUsefulDesktopSizes();
    void keepsTransparentOuterCorners();
};

void ApplicationIconTest::exposesUsefulDesktopSizes()
{
    const QIcon icon = remote::ui::applicationIcon();
    QVERIFY(!icon.isNull());

    for (const int size : {16, 24, 32, 48, 64, 128, 256}) {
        const QPixmap pixmap = icon.pixmap(size, size);
        QCOMPARE(pixmap.size(), QSize(size, size));
        QVERIFY(!pixmap.isNull());
    }
}

void ApplicationIconTest::keepsTransparentOuterCorners()
{
    const QImage image = remote::ui::applicationIcon().pixmap(128, 128).toImage();
    QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
    QVERIFY(image.pixelColor(64, 64).alpha() > 0);
}

QTEST_MAIN(ApplicationIconTest)

#include "tst_applicationicon.moc"
