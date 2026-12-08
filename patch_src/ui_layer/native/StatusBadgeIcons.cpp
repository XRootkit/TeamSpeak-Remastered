#include "StatusBadgeIcons.h"

#include <QtCore/QHash>
#include <QtCore/QSharedPointer>
#include <QtGui/QIconEngine>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtSvg/QSvgRenderer>

namespace {
// 白色线性符号（24 坐标系），与效果图 07 一致
QString glyph(const QString &kind) {
    if (kind == QLatin1String("talk")) return QStringLiteral("<rect x='9' y='3.5' width='6' height='10.5' rx='3' fill='#fff'/><path d='M5.5 11a6.5 6.5 0 0 0 13 0M12 17.5V20.5M2.5 8v4M21.5 8v4'/>");
    if (kind == QLatin1String("micoff")) return QStringLiteral("<rect x='9' y='3.5' width='6' height='10.5' rx='3'/><path d='M5.5 11a6.5 6.5 0 0 0 13 0M12 17.5V20.5M4 3.5l16 17'/>");
    if (kind == QLatin1String("spkoff")) return QStringLiteral("<path d='M4 9.5h3.5L12 5.5v13l-4.5-4H4z'/><path d='M16 9.5l5 5M21 9.5l-5 5'/>");
    if (kind == QLatin1String("away")) return QStringLiteral("<path d='M20 14.5A8 8 0 0 1 9.5 4a8 8 0 1 0 10.5 10.5z' fill='#1A1500'/>");
    return QStringLiteral("<path d='M9 3.5v4.5M15 3.5v4.5M6.5 8h11v3a5.5 5.5 0 0 1-11 0zM12 16.5v4'/><path d='M4 4l16 16'/>");   // 未连接
}

QByteArray svgFor(const QString &kind) {
    static const QHash<QString, QString> colors{
        {QStringLiteral("talk"), QStringLiteral("#2FBF71")}, {QStringLiteral("micoff"), QStringLiteral("#F0A44B")},
        {QStringLiteral("spkoff"), QStringLiteral("#EF5B54")}, {QStringLiteral("away"), QStringLiteral("#E8B931")},
        {QStringLiteral("offline"), QStringLiteral("#6B717C")}};
    QString svg = QStringLiteral(
        "<svg xmlns='http://www.w3.org/2000/svg' width='256' height='256' viewBox='0 0 256 256'><defs>"
        "<linearGradient id='a' x1='0' y1='0' x2='1' y2='1'><stop offset='0' stop-color='#8A8DFF'/><stop offset='1' stop-color='#5B5FE8'/></linearGradient>"
        "<linearGradient id='k' x1='0' y1='0' x2='0' y2='1'><stop offset='0' stop-color='#23252D'/><stop offset='1' stop-color='#0C0D10'/></linearGradient></defs>"
        "<rect x='8' y='8' width='240' height='240' rx='58' fill='url(#k)'/>"
        "<rect x='11' y='11' width='234' height='234' rx='55' fill='none' stroke='url(#a)' stroke-width='6'/>"
        "<g transform='translate(40 40) scale(7.33)'><path d='M4.5 14.5v-2.5a7.5 7.5 0 0 1 15 0v2.5' fill='none' stroke='#fff' stroke-width='2.1' stroke-linecap='round'/>"
        "<rect x='3.5' y='13.5' width='4' height='6.5' rx='1.8' fill='#fff'/><rect x='16.5' y='13.5' width='4' height='6.5' rx='1.8' fill='#fff'/></g>"
        "<g transform='translate(97 104) scale(2.6)' fill='#fff' opacity='.9'><rect x='0' y='9' width='3' height='6' rx='1.5'/><rect x='6' y='5' width='3' height='14' rx='1.5'/><rect x='12' y='8' width='3' height='8' rx='1.5'/></g>");
    if (kind == QLatin1String("offline")) svg += QStringLiteral("<rect x='8' y='8' width='240' height='240' rx='58' fill='#0C0D10' opacity='.55'/>");
    if (kind != QLatin1String("online"))
        svg += QStringLiteral("<circle cx='196' cy='196' r='62' fill='#0C0D10'/><circle cx='196' cy='196' r='52' fill='%1'/>"
            "<g transform='translate(165 165) scale(2.6)' fill='none' stroke='%3' stroke-width='2.4' stroke-linecap='round' stroke-linejoin='round'>%2</g>")
            .arg(colors.value(kind), glyph(kind), kind == QLatin1String("away") ? QStringLiteral("#1A1500") : QStringLiteral("#fff"));   // 黄底用深色符号
    svg += QStringLiteral("</svg>");
    return svg.toUtf8();
}

class BadgeEngine final : public QIconEngine {
public:
    explicit BadgeEngine(const QString &state) : kind(state), renderer(QSharedPointer<QSvgRenderer>::create(svgFor(state))) {}
    QIconEngine *clone() const override { return new BadgeEngine(kind); }
    QString key() const override { return QStringLiteral("MacLightStatusBadge"); }
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode, QIcon::State) override {
        if (!painter || rect.isEmpty() || !renderer->isValid()) return;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        renderer->render(painter, QRectF(rect));
        painter->restore();
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap output(size);
        output.fill(Qt::transparent);
        QPainter painter(&output);
        paint(&painter, QRect(QPoint(), size), mode, state);
        return output;
    }
private:
    QString kind;
    QSharedPointer<QSvgRenderer> renderer;
};

QString kindFor(const QString &role) {
    if (role == QLatin1String("PLAYER_OFF") || role == QLatin1String("PLAYER_COMMANDER_OFF")) return QStringLiteral("online");
    if (role == QLatin1String("PLAYER_ON") || role == QLatin1String("PLAYER_COMMANDER_ON") || role == QLatin1String("PLAYER_WHISPER")) return QStringLiteral("talk");
    if (role == QLatin1String("INPUT_MUTED") || role == QLatin1String("HARDWARE_INPUT_MUTED")) return QStringLiteral("micoff");
    if (role == QLatin1String("OUTPUT_MUTED") || role == QLatin1String("HARDWARE_OUTPUT_MUTED")) return QStringLiteral("spkoff");
    if (role == QLatin1String("AWAY")) return QStringLiteral("away");
    return QStringLiteral("offline");
}
}

QIcon statusBadgeIcon(const QString &role) {
    static QHash<QString, QIcon> cache;
    const QString kind = kindFor(role);
    auto found = cache.constFind(kind);
    if (found != cache.cend()) return found.value();
    const QIcon icon(new BadgeEngine(kind));
    cache.insert(kind, icon);
    return icon;
}
