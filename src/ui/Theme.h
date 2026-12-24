#pragma once

#include <QColor>
#include <QObject>
#include <QtQml/qqmlregistration.h>

class ThemeTokens final : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(Theme)
    QML_SINGLETON

    Q_PROPERTY(QColor background READ background CONSTANT FINAL)
    Q_PROPERTY(QColor surface READ surface CONSTANT FINAL)
    Q_PROPERTY(QColor surfaceRaised READ surfaceRaised CONSTANT FINAL)
    Q_PROPERTY(QColor field READ field CONSTANT FINAL)
    Q_PROPERTY(QColor border READ border CONSTANT FINAL)
    Q_PROPERTY(QColor borderFocus READ borderFocus CONSTANT FINAL)
    Q_PROPERTY(QColor text READ text CONSTANT FINAL)
    Q_PROPERTY(QColor textMuted READ textMuted CONSTANT FINAL)
    Q_PROPERTY(QColor accent READ accent CONSTANT FINAL)
    Q_PROPERTY(QColor accentHover READ accentHover CONSTANT FINAL)
    Q_PROPERTY(QColor success READ success CONSTANT FINAL)
    Q_PROPERTY(QColor warning READ warning CONSTANT FINAL)
    Q_PROPERTY(QColor danger READ danger CONSTANT FINAL)
    Q_PROPERTY(int radiusSmall READ radiusSmall CONSTANT FINAL)
    Q_PROPERTY(int radius READ radius CONSTANT FINAL)
    Q_PROPERTY(int spacing READ spacing CONSTANT FINAL)

public:
    explicit ThemeTokens(QObject *parent = nullptr)
        : QObject(parent)
    {
    }

    [[nodiscard]] QColor background() const { return QColor(QStringLiteral("#0B0F17")); }
    [[nodiscard]] QColor surface() const { return QColor(QStringLiteral("#121824")); }
    [[nodiscard]] QColor surfaceRaised() const { return QColor(QStringLiteral("#182131")); }
    [[nodiscard]] QColor field() const { return QColor(QStringLiteral("#0E1420")); }
    [[nodiscard]] QColor border() const { return QColor(QStringLiteral("#273246")); }
    [[nodiscard]] QColor borderFocus() const { return QColor(QStringLiteral("#5B8CFF")); }
    [[nodiscard]] QColor text() const { return QColor(QStringLiteral("#F1F5FC")); }
    [[nodiscard]] QColor textMuted() const { return QColor(QStringLiteral("#93A0B5")); }
    [[nodiscard]] QColor accent() const { return QColor(QStringLiteral("#5B8CFF")); }
    [[nodiscard]] QColor accentHover() const { return QColor(QStringLiteral("#75A0FF")); }
    [[nodiscard]] QColor success() const { return QColor(QStringLiteral("#45C486")); }
    [[nodiscard]] QColor warning() const { return QColor(QStringLiteral("#F0B35A")); }
    [[nodiscard]] QColor danger() const { return QColor(QStringLiteral("#F06A78")); }
    [[nodiscard]] int radiusSmall() const { return 7; }
    [[nodiscard]] int radius() const { return 11; }
    [[nodiscard]] int spacing() const { return 8; }
};
