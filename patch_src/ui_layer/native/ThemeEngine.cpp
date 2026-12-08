#include "ThemeEngine.h"
#include "BackgroundAppearance.h"

#include <windows.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QThread>
#include <QtCore/QVector>
#include <QtGui/QFont>
#include <QtGui/QPainter>

namespace {
struct Watcher { QPointer<QObject> context; std::function<void()> changed; };

struct State {
    bool installed = false;
    bool settingsLoaded = false;
    QString mode = QStringLiteral("dark");
    QColor accent = QColor(QStringLiteral("#6E72F5"));
    ThemeColors colors;
    quint64 revision = 1;
    QString controlsDirectory;
    QVector<Watcher> watchers;
};

State &state() { static State value; return value; }
bool guiThread() { return qApp && QThread::currentThread() == qApp->thread(); }

const QStringList &accentChoices() {
    static const QStringList value{QStringLiteral("#6E72F5"), QStringLiteral("#2E7CF6"), QStringLiteral("#16A3A3"),
        QStringLiteral("#3DB36B"), QStringLiteral("#F08A3E"), QStringLiteral("#E5537A")};
    return value;
}

QColor mix(const QColor &a, const QColor &b, qreal t) {
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
        a.blueF() + (b.blueF() - a.blueF()) * t, a.alphaF() + (b.alphaF() - a.alphaF()) * t);
}

bool systemPrefersDark() {
    DWORD value = 1, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) return false;
    return value == 0;
}

// 色板与效果图 B 一致；强调色只影响强调相关派生色
ThemeColors buildColors(bool dark, const QColor &accent) {
    ThemeColors c;
    c.dark = dark;
    auto set = [](QColor &target, const char *value) { target = QColor(QLatin1String(value)); };
    if (dark) {
        set(c.frame, "#0C0D10"); set(c.side, "#111216"); set(c.center, "#0F1014"); set(c.inspector, "#111216");
        set(c.surface, "#17191E"); set(c.surface2, "#1F2228"); set(c.hover, "#1D1F27"); set(c.border, "#2A2D35"); set(c.line, "#1E2026");
        set(c.text, "#E4E6EA"); set(c.text2, "#C9CDD4"); set(c.muted, "#8A909B"); set(c.faint, "#5C626D"); set(c.disabled, "#4A4F58");
        set(c.icon, "#9AA0AA"); set(c.iconHover, "#E4E6EA"); set(c.iconFill, "#1A1C21");
        set(c.talk, "#3DD68C"); set(c.warn, "#F0A44B"); set(c.warnBg, "#2A2116"); set(c.away, "#E8B931"); set(c.awayBg, "#2B2612"); set(c.danger, "#F0716A"); set(c.dangerBg, "#2C1819");
    } else {
        // 3.7.4 浅色「柔灰」：不再使用纯白，整体降低亮度，避免刺眼；文字对比度保持清晰
        set(c.frame, "#DCDFE4"); set(c.side, "#E6E8EC"); set(c.center, "#ECEEF1"); set(c.inspector, "#E6E8EC");
        set(c.surface, "#F1F2F4"); set(c.surface2, "#DADDE3"); set(c.hover, "#D9DCE2"); set(c.border, "#CDD1D8"); set(c.line, "#D3D7DD");
        set(c.text, "#1C1E23"); set(c.text2, "#3A3E46"); set(c.muted, "#5E6470"); set(c.faint, "#8B919B"); set(c.disabled, "#A6ABB3");
        set(c.icon, "#50565F"); set(c.iconHover, "#1C1E23"); set(c.iconFill, "#EEF0F2");
        set(c.talk, "#13894D"); set(c.warn, "#B65F08"); set(c.warnBg, "#F3E2CC"); set(c.away, "#8C6900"); set(c.awayBg, "#F0E5C2"); set(c.danger, "#B8362F"); set(c.dangerBg, "#F2D9D6");
    }
    c.accent = accent;
    c.accentHover = dark ? mix(accent, Qt::white, .14) : mix(accent, Qt::black, .1);
    c.accentPressed = dark ? mix(accent, Qt::black, .16) : mix(accent, Qt::black, .2);
    c.accentText = QColor(Qt::white);
    c.selection = accent; c.selection.setAlpha(dark ? 56 : 36);
    return c;
}

QString settingsFile() {
    const QString root = backgroundSettingsDirectory();
    return root.isEmpty() ? QString() : QDir(root).filePath(QStringLiteral("appearance.json"));
}

void recompute() {
    State &s = state();
    const bool dark = s.mode == QLatin1String("system") ? systemPrefersDark() : s.mode != QLatin1String("light");
    s.colors = buildColors(dark, s.accent);
    ++s.revision;
    // 控件图片按主题换色后写入临时目录，样式表通过本地路径引用
    const QString key = QString::fromLatin1(QCryptographicHash::hash((QString::number(dark) + s.accent.name()).toUtf8(), QCryptographicHash::Sha1).toHex().left(12));
    const QString directory = QDir(QDir::tempPath()).filePath(QStringLiteral("maclight-theme-") + key);
    QDir().mkpath(directory);
    QDirIterator it(QStringLiteral(":/maclight/controls"), QStringList{QStringLiteral("*.svg")}, QDir::Files);
    while (it.hasNext()) {
        const QString source = it.next();
        const QString target = QDir(directory).filePath(QFileInfo(source).fileName());
        if (QFileInfo::exists(target)) continue;
        QFile input(source);
        if (!input.open(QIODevice::ReadOnly)) continue;
        QSaveFile output(target);
        if (output.open(QIODevice::WriteOnly)) { output.write(recolorThemeSvg(input.readAll(), QStringLiteral("control"))); output.commit(); }
    }
    s.controlsDirectory = QDir::fromNativeSeparators(directory);
}

void load() {
    State &s = state();
    const QString path = settingsFile();
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly) || file.size() > 4096) return;
    const QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
    const QString mode = object.value(QStringLiteral("theme")).toString();
    if (mode == QLatin1String("dark") || mode == QLatin1String("light") || mode == QLatin1String("system")) s.mode = mode;
    const QColor accent(object.value(QStringLiteral("accent")).toString());
    if (accent.isValid()) s.accent = accent;
}

void notify() {
    State &s = state();
    for (int i = s.watchers.size() - 1; i >= 0; --i) {
        if (!s.watchers[i].context) { s.watchers.remove(i); continue; }
        s.watchers[i].changed();
    }
}

QString hex(const QColor &color) { return color.name(QColor::HexRgb).toUpper(); }
}

// 显式安装时读取用户设置；若此前已被提前调用（皮肤目录尚未就绪），在目录就绪后补读一次
void installThemeEngine() {
    State &s = state();
    if (!guiThread()) return;
    if (s.installed && s.settingsLoaded) return;
    if (!backgroundSettingsDirectory().isEmpty()) { load(); s.settingsLoaded = true; }
    s.installed = true;
    recompute();
}

const ThemeColors &themeColors() {
    State &s = state();
    // 提前调用时只生成默认色板，不标记为已读取设置
    if (!s.installed) { s.installed = true; recompute(); }
    return s.colors;
}
quint64 themeRevision() { return state().revision; }
QString themeMode() { return state().mode; }
QColor themeAccent() { return state().accent; }
QStringList themeAccentChoices() { return accentChoices(); }

bool setThemeAppearance(const QString &mode, const QColor &accent, QString *error) {
    State &s = state();
    if (!guiThread()) return false;
    if (mode != QLatin1String("dark") && mode != QLatin1String("light") && mode != QLatin1String("system")) {
        if (error) *error = QStringLiteral("主题模式无效。");
        return false;
    }
    if (!accent.isValid()) { if (error) *error = QStringLiteral("强调色无效。"); return false; }
    const QString path = settingsFile();
    if (!path.isEmpty()) {
        // 皮肤设置目录可能尚未由背景模块创建
        QDir().mkpath(QFileInfo(path).absolutePath());
        QSaveFile output(path);
        const QJsonObject object{{QStringLiteral("schemaVersion"), 1}, {QStringLiteral("theme"), mode}, {QStringLiteral("accent"), hex(accent)}};
        if (!output.open(QIODevice::WriteOnly) || output.write(QJsonDocument(object).toJson()) < 0 || !output.commit()) {
            if (error) *error = QStringLiteral("外观设置无法保存。");
            return false;
        }
    }
    const bool changed = s.mode != mode || s.accent != accent;
    s.mode = mode; s.accent = accent;
    if (changed) { recompute(); notify(); }
    return true;
}

QString renderThemeTemplate(const QString &text) {
    const ThemeColors &c = themeColors();
    const QHash<QString, QColor> tokens{
        {QStringLiteral("frame"), c.frame}, {QStringLiteral("side"), c.side}, {QStringLiteral("center"), c.center},
        {QStringLiteral("inspector"), c.inspector}, {QStringLiteral("surface"), c.surface}, {QStringLiteral("surface2"), c.surface2},
        {QStringLiteral("hover"), c.hover}, {QStringLiteral("border"), c.border}, {QStringLiteral("line"), c.line},
        {QStringLiteral("text"), c.text}, {QStringLiteral("text2"), c.text2}, {QStringLiteral("muted"), c.muted},
        {QStringLiteral("faint"), c.faint}, {QStringLiteral("disabled"), c.disabled}, {QStringLiteral("icon"), c.icon},
        {QStringLiteral("talk"), c.talk}, {QStringLiteral("warn"), c.warn}, {QStringLiteral("warnBg"), c.warnBg}, {QStringLiteral("away"), c.away}, {QStringLiteral("awayBg"), c.awayBg},
        {QStringLiteral("danger"), c.danger}, {QStringLiteral("dangerBg"), c.dangerBg}, {QStringLiteral("accent"), c.accent},
        {QStringLiteral("accentHover"), c.accentHover}, {QStringLiteral("accentPressed"), c.accentPressed},
        {QStringLiteral("accentText"), c.accentText}, {QStringLiteral("selection"), c.selection}};
    static const QRegularExpression pattern(QStringLiteral("\\$\\{([A-Za-z0-9]+)(?:/(\\d{1,3}))?\\}"));
    QString output;
    output.reserve(text.size() + 1024);
    int last = 0;
    auto it = pattern.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        output += text.midRef(last, match.capturedStart() - last);
        const QString name = match.captured(1);
        if (name == QLatin1String("controls")) {
            output += state().controlsDirectory;
        } else if (tokens.contains(name)) {
            QColor color = tokens.value(name);
            if (!match.captured(2).isEmpty()) color.setAlpha(qBound(0, match.captured(2).toInt(), 255));
            output += color.alpha() == 255 ? hex(color)
                : QStringLiteral("rgba(%1,%2,%3,%4)").arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
        } else {
            output += match.captured(0);
        }
        last = match.capturedEnd();
    }
    output += text.midRef(last);
    return output;
}

QByteArray recolorThemeSvg(const QByteArray &svg, const QString &variant) {
    const ThemeColors &c = themeColors();
    QString text = QString::fromUtf8(svg);
    QHash<QString, QColor> map{
        {QStringLiteral("#6E6E73"), c.icon}, {QStringLiteral("#1C1C1E"), c.iconHover}, {QStringLiteral("#7F9EB5"), c.accent},
        {QStringLiteral("#8E8E93"), c.disabled}, {QStringLiteral("#FAFBFC"), c.iconFill}, {QStringLiteral("#F6F8FA"), c.iconFill},
        {QStringLiteral("#91B6D0"), c.accentHover}, {QStringLiteral("#86AAC4"), c.accentHover}, {QStringLiteral("#AFCBE0"), c.accentHover},
        {QStringLiteral("#5C819D"), c.accentPressed}};
    if (c.dark) {
        map.insert(QStringLiteral("#1BA467"), c.talk);
        map.insert(QStringLiteral("#DD525B"), c.danger);
        map.insert(QStringLiteral("#D88227"), c.warn);
        map.insert(QStringLiteral("#4D7FA7"), QColor(QStringLiteral("#7AA7D6")));
        map.insert(QStringLiteral("#EDF6FC"), c.surface2);
        map.insert(QStringLiteral("#F2F8FD"), c.surface2);
        map.insert(QStringLiteral("#DDECF6"), c.surface2);
    }
    // 控件图片中的白色对勾保留；其余按映射替换（大小写不敏感）
    Q_UNUSED(variant);
    static const QRegularExpression color(QStringLiteral("#[0-9A-Fa-f]{6}\\b"));
    QString output;
    int last = 0;
    auto it = color.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        output += text.midRef(last, match.capturedStart() - last);
        const QString key = match.captured(0).toUpper();
        output += map.contains(key) ? hex(map.value(key)) : match.captured(0);
        last = match.capturedEnd();
    }
    output += text.midRef(last);
    return output.toUtf8();
}

void watchTheme(QObject *context, const std::function<void()> &changed) {
    if (!context || !changed) return;
    state().watchers.push_back(Watcher{context, changed});
}

QString avatarInitialFor(const QString &displayName) {
    QString name = displayName;
    static const QRegularExpression suffix(QStringLiteral("\\s*(\\[[^\\]]*\\]|（[^）]*）|\\([^)]*\\))\\s*"));
    name.remove(suffix);
    name = name.trimmed();
    if (name.isEmpty()) return QStringLiteral("?");
    // 拉丁字母名字取首字母大写，中文名字取最后一个字（与效果图一致）
    const QChar last = name.at(name.size() - 1);
    if (last.script() == QChar::Script_Han) return QString(last);
    if (name.at(0).isLetterOrNumber()) return QString(name.at(0)).toUpper();
    return QString(last);
}

QColor avatarColorFor(const QString &displayName) {
    static const QVector<QColor> palette{QColor(QStringLiteral("#5B8DEF")), QColor(QStringLiteral("#2FA67A")), QColor(QStringLiteral("#E0884A")),
        QColor(QStringLiteral("#9B6BDB")), QColor(QStringLiteral("#D45D79")), QColor(QStringLiteral("#3BA9B8")), QColor(QStringLiteral("#7B8A3C")), QColor(QStringLiteral("#C9733A"))};
    QString name = displayName;
    static const QRegularExpression suffix(QStringLiteral("\\s*(\\[[^\\]]*\\]|（[^）]*）|\\([^)]*\\))\\s*"));
    name.remove(suffix);
    const QByteArray hash = QCryptographicHash::hash(name.trimmed().toUtf8(), QCryptographicHash::Md5);
    return palette.at(static_cast<quint8>(hash.at(0)) % palette.size());
}

void paintInitialAvatar(QPainter *painter, const QRectF &bounds, const QString &displayName) {
    if (!painter || bounds.isEmpty()) return;
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setRenderHint(QPainter::TextAntialiasing, true);
    painter->setPen(Qt::NoPen);
    painter->setBrush(avatarColorFor(displayName));
    painter->drawEllipse(bounds);
    QFont font(QStringLiteral("Microsoft YaHei UI"));
    font.setPixelSize(qMax(8, qRound(bounds.height() * 0.44)));
    font.setWeight(QFont::DemiBold);
    painter->setFont(font);
    painter->setPen(Qt::white);
    painter->drawText(bounds, Qt::AlignCenter, avatarInitialFor(displayName));
    painter->restore();
}