// 3.7.10 起：按键通话 / 语音感应一键切换（效果图 12 · 方案 A）
// 竖栏齿轮上方的模式按钮 + 语音中心状态行的彩色模式标签。切换全部交给原“选项 → 输入”页完成。
// 3.7.13：合并进正式版，由「设置 → 输入」页标题栏的快捷切换开关控制（效果图 15，默认开启）。

#include "VoiceMode.h"
#include "BackgroundAppearance.h"
#include "NativeAvatar.h"
#include "ThemeEngine.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QTimer>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtSql/QSqlDatabase>
#include <QtSql/QSqlQuery>
#include <QtSvg/QSvgRenderer>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QAction>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QRadioButton>
#include <QtWidgets/QStackedWidget>

namespace {

// ---------- 快捷切换开关（默认开启）----------
QString shortcutFile() {
    const QString root = backgroundSettingsDirectory();
    return root.isEmpty() ? QString() : QDir(root).filePath(QStringLiteral("voice-mode.json"));
}
struct ShortcutState { bool loaded = false; bool enabled = true; };
ShortcutState &shortcutState() {
    static ShortcutState state;
    if (!state.loaded) {
        state.loaded = true;
        QFile file(shortcutFile());
        if (!shortcutFile().isEmpty() && file.open(QIODevice::ReadOnly)) {
            const QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
            if (object.contains(QStringLiteral("shortcutEnabled"))) state.enabled = object.value(QStringLiteral("shortcutEnabled")).toBool(true);
        }
    }
    return state;
}

// ---------- 读取当前模式 ----------
QString settingsPath() {
    QString root;
    const QString cache = nativeAvatarCacheRoot();
    if (!cache.isEmpty()) root = QFileInfo(cache).absolutePath();
    if (root.isEmpty()) root = qEnvironmentVariable("TS3_CONFIG_DIR");
    if (root.isEmpty()) { const QString roaming = qEnvironmentVariable("APPDATA"); if (!roaming.isEmpty()) root = QDir(roaming).filePath(QStringLiteral("TS3Client")); }
    return root.isEmpty() ? QString() : QDir(root).filePath(QStringLiteral("settings.db"));
}

struct ModeCache {
    VoiceMode mode = VoiceMode::Unknown;
    QDateTime stamp;
    QElapsedTimer checked;
};
ModeCache &modeCache() { static ModeCache cache; return cache; }

// 只读查询两行：默认采集配置名，以及该配置的预处理参数；只解析 vad 与 continous_transmission
VoiceMode readVoiceMode(const QString &path) {
    VoiceMode mode = VoiceMode::Unknown;
    const QString connection = QStringLiteral("maclightVoiceModeRead");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(path);
        db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=200"));
        if (db.open()) {
            QString profile;
            QSqlQuery query(db);
            if (query.exec(QStringLiteral("SELECT value FROM Profiles WHERE key='DefaultCaptureProfile'")) && query.next()) profile = query.value(0).toString().trimmed();
            query.prepare(QStringLiteral("SELECT value FROM Profiles WHERE key=?"));
            query.addBindValue(QStringLiteral("Capture/%1/PreProcessing").arg(profile));
            if (query.exec() && query.next()) {
                bool vad = false, continuous = false;
                for (const QString &line : query.value(0).toString().split(QLatin1Char('\n'))) {
                    const QString text = line.trimmed();
                    if (text == QStringLiteral("vad=true")) vad = true;
                    else if (text == QStringLiteral("continous_transmission=true")) continuous = true;
                }
                mode = continuous ? VoiceMode::Continuous : vad ? VoiceMode::VoiceActivation : VoiceMode::PushToTalk;
            }
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connection);
    return mode;
}

// ---------- 绘制辅助 ----------
QPixmap strokePixmap(const QString &paths, const QColor &color, int size, qreal ratio, qreal width = 1.8) {
    const QString svg = QStringLiteral("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='%1' stroke-width='%2' stroke-linecap='round' stroke-linejoin='round'>%3</svg>")
        .arg(color.name()).arg(width).arg(paths);
    QSvgRenderer renderer(svg.toUtf8());
    QPixmap pixmap(QSize(size, size) * ratio);
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    renderer.render(&painter, QRectF(0, 0, size, size));
    return pixmap;
}
QColor withAlpha(QColor color, int alpha) { color.setAlpha(alpha); return color; }

// ---------- 切换结果提示（显示在按钮右侧，约 2.2 秒后消失）----------
class VoiceModeToast final : public QWidget {
public:
    VoiceModeToast() : QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint) {
        setObjectName(QStringLiteral("MacLightVoiceModeToast"));
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hideTimer.setSingleShot(true);
        QObject::connect(&hideTimer, &QTimer::timeout, this, [this] { hide(); });
    }
    void popup(QWidget *anchor, const QString &title, const QString &strong, const QColor &color, const QString &detail) {
        line1 = title; bold = strong; accent = color; line2 = detail;
        QFont big = font(); big.setPixelSize(12);
        QFont small = font(); small.setPixelSize(11);
        const int w = qMax(QFontMetrics(big).horizontalAdvance(line1 + bold) + 22, QFontMetrics(small).horizontalAdvance(line2)) + 26;
        resize(w, line2.isEmpty() ? 34 : 50);
        if (anchor) {
            const QPoint at = anchor->mapToGlobal(QPoint(anchor->width() + 10, anchor->height() / 2 - height() / 2));
            move(at);
        }
        show(); raise(); update();
        hideTimer.start(2200);
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const ThemeColors &c = themeColors();
        painter.setPen(QPen(c.border, 1));
        painter.setBrush(c.surface);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
        painter.drawPixmap(QRect(11, 10, 14, 14), strokePixmap(QStringLiteral("<path d='M7 7h11l-3-3M17 17H6l3 3'/>"), accent, 14, devicePixelRatioF(), 2));
        QFont big = font(); big.setPixelSize(12);
        painter.setFont(big); painter.setPen(c.text);
        const int textLeft = 31;
        painter.drawText(QRect(textLeft, 8, width(), 18), Qt::AlignVCenter | Qt::AlignLeft, line1);
        QFont strongFont = big; strongFont.setBold(true);
        painter.setFont(strongFont); painter.setPen(accent);
        painter.drawText(QRect(textLeft + QFontMetrics(big).horizontalAdvance(line1), 8, width(), 18), Qt::AlignVCenter | Qt::AlignLeft, bold);
        if (!line2.isEmpty()) {
            QFont small = font(); small.setPixelSize(11);
            painter.setFont(small); painter.setPen(c.faint);
            painter.drawText(QRect(11, 28, width() - 18, 16), Qt::AlignVCenter | Qt::AlignLeft, line2);
        }
    }
private:
    QString line1, bold, line2;
    QColor accent;
    QTimer hideTimer;
};
VoiceModeToast *toast() { static QPointer<VoiceModeToast> instance; if (!instance) instance = new VoiceModeToast; return instance; }

// 选项窗口一旦隐藏或关闭就恢复为不透明：原客户端若复用这个窗口，下次用齿轮打开时不会是透明的
class OpacityGuard final : public QObject {
public:
    explicit OpacityGuard(QWidget *dialog) : QObject(dialog) { setObjectName(QStringLiteral("maclightVoiceModeOpacityGuard")); dialog->installEventFilter(this); }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::Hide && watched->isWidgetType()) static_cast<QWidget *>(watched)->setWindowOpacity(1.0);
        return false;
    }
};
void guardOpacity(QWidget *dialog) {
    if (!dialog->findChild<QObject *>(QStringLiteral("maclightVoiceModeOpacityGuard"), Qt::FindDirectChildrenOnly)) new OpacityGuard(dialog);
}

// ---------- 切换：后台打开原选项窗口 ----------
QString plainMenuText(QString text) {
    text.remove(QLatin1Char('&'));
    static const QRegularExpression suffix(QStringLiteral("\\s*\\([^)]*\\)\\s*$"));
    text.remove(suffix);
    return text.remove(QStringLiteral("…")).remove(QStringLiteral("...")).trimmed();
}

QMainWindow *mainWindow() {
    for (QWidget *widget : QApplication::topLevelWidgets()) if (widget->inherits("MainWindow")) return qobject_cast<QMainWindow *>(widget);
    return nullptr;
}

class VoiceModeSwitcher final : public QObject {
public:
    VoiceModeSwitcher() : QObject(qApp) {
        setObjectName(QStringLiteral("maclightVoiceModeSwitcher"));
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, this, [this] { finish(false, QStringLiteral("没有打开原选项窗口")); });
    }
    bool busy() const { return active; }
    void start(QWidget *anchorWidget) {
        // 上一次切换意外没有结束（超过 5 秒）时直接作废，不让按钮一直失效
        if (active && activeSince.isValid() && activeSince.elapsed() > 5000) finish(false, QStringLiteral("上一次切换超时"));
        anchor = anchorWidget;
        if (active) { notify(QStringLiteral("正在切换，"), QStringLiteral("请稍候"), themeColors().muted, QString()); return; }
        for (QWidget *widget : QApplication::topLevelWidgets()) {
            if (!widget->inherits("OptionsDialog") || !widget->isVisible()) continue;
            // 之前遗留的透明选项窗口：恢复可见后取消关闭，再继续切换
            if (widget->windowOpacity() < 0.05) { widget->setWindowOpacity(1.0); closeDialog(widget, false); continue; }
            // 用户自己开着选项窗口时不接管，避免改掉正在编辑的设置
            notify(QStringLiteral("选项窗口已打开，"), QStringLiteral("请在「输入」页切换"), themeColors().warn, QString());
            return;
        }
        QMainWindow *main = mainWindow();
        QAction *options = nullptr;
        if (main) for (QAction *action : main->findChildren<QAction *>()) if (plainMenuText(action->text()) == QStringLiteral("选项")) { options = action; break; }
        if (!options) { notify(QStringLiteral("切换失败："), QStringLiteral("找不到原选项"), themeColors().danger, QString()); return; }
        const VoiceMode now = currentVoiceMode();
        target = now == VoiceMode::PushToTalk ? VoiceMode::VoiceActivation : VoiceMode::PushToTalk;
        active = true;
        activeSince.start();
        qApp->installEventFilter(this);
        timeout.start(3000);
        options->trigger();
    }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (active && event->type() == QEvent::Show && watched->isWidgetType() && watched->inherits("OptionsDialog")) {
            auto *dialog = static_cast<QWidget *>(watched);
            // 显示事件早于系统窗口真正出现：此时设为全透明，整个切换过程不可见
            dialog->setWindowOpacity(0.0);
            guardOpacity(dialog);
            const QPointer<QWidget> guarded(dialog);
            QTimer::singleShot(0, this, [this, guarded] { operate(guarded); });
            // 兜底：4 秒后窗口仍在且仍透明，就显示出来交给用户处理
            QTimer::singleShot(4000, this, [this, guarded] {
                if (!guarded || !guarded->isVisible() || guarded->windowOpacity() > 0.05) return;
                guarded->setWindowOpacity(1.0); guarded->raise(); guarded->activateWindow();
                notify(QStringLiteral("切换没有自动完成，"), QStringLiteral("请在选项窗口中手动切换"), themeColors().warn, QString());
            });
        }
        return false;
    }
private:
    bool active = false;
    QElapsedTimer activeSince;
    VoiceMode target = VoiceMode::Unknown;
    QPointer<QWidget> anchor;
    QTimer timeout;

    void operate(QWidget *dialog) {
        if (!active) return;
        if (!dialog) { finish(false, QStringLiteral("选项窗口已关闭")); return; }
        auto *ptt = dialog->findChild<QRadioButton *>(QStringLiteral("radioButtonPTT"));
        auto *vad = dialog->findChild<QRadioButton *>(QStringLiteral("radioButtonVAD"));
        if (!ptt || !vad) { closeDialog(dialog, false); finish(false, QStringLiteral("找不到输入模式选项")); return; }
        // 3.7.13：以选项窗口里的实际状态决定切换方向。缓存的模式可能过期（刚在设置里手动改过，或读取配置时恰逢客户端写入），
        // 按过期的模式切换会选中本来就选中的选项，看起来“点了没反应”。
        target = ptt->isChecked() ? VoiceMode::VoiceActivation : VoiceMode::PushToTalk;
        QRadioButton *radio = target == VoiceMode::PushToTalk ? ptt : vad;
        QString hotkey;
        if (auto *key = dialog->findChild<QAbstractButton *>(QStringLiteral("hotkeyPushButton"))) hotkey = key->text().trimmed();
        if (!radio->isChecked()) radio->click();
        const bool ok = radio->isChecked();
        closeDialog(dialog, ok);
        finish(ok, ok ? QString() : QStringLiteral("原选项没有接受这个模式"), hotkey);
    }
    // 成功时按原“确定”（应用并保存后关闭）；失败时按“取消”，不留下任何改动
    void closeDialog(QWidget *dialog, bool accept) {
        QDialogButtonBox *box = dialog->findChild<QDialogButtonBox *>(QString(), Qt::FindDirectChildrenOnly);
        if (!box) box = dialog->findChild<QDialogButtonBox *>();
        QAbstractButton *button = box ? box->button(accept ? QDialogButtonBox::Ok : QDialogButtonBox::Cancel) : nullptr;
        if (!button && box) for (QAbstractButton *candidate : box->buttons()) if (candidate->text().remove(QLatin1Char('&')).startsWith(accept ? QStringLiteral("确定") : QStringLiteral("取消"))) { button = candidate; break; }
        if (button) button->click();
        else if (auto *real = qobject_cast<QDialog *>(dialog)) { if (accept) real->accept(); else real->reject(); }
        else dialog->close();
    }
    void finish(bool ok, const QString &reason, const QString &hotkey = QString()) {
        if (!active) return;
        active = false;
        timeout.stop();
        qApp->removeEventFilter(this);
        if (!ok) { notify(QStringLiteral("切换失败："), reason, themeColors().danger, QString()); return; }
        ModeCache &cache = modeCache();
        cache.mode = target;
        cache.checked.start();
        const QFileInfo info(settingsPath());
        cache.stamp = info.exists() ? info.lastModified() : QDateTime();
        QString detail = voiceModeHint(target) + QStringLiteral(" · 所有已连接服务器同时生效");
        if (target == VoiceMode::PushToTalk && (hotkey.isEmpty() || hotkey.contains(QStringLiteral("未分配"))))
            detail = QStringLiteral("还没有设置按键通话热键，请在「设置 → 输入」中设置");
        else if (target == VoiceMode::PushToTalk) detail = QStringLiteral("按住 %1 说话 · 所有已连接服务器同时生效").arg(hotkey);
        notify(QStringLiteral("已切换为 "), voiceModeName(target), voiceModeColor(target), detail);
    }
    void notify(const QString &title, const QString &strong, const QColor &color, const QString &detail) {
        toast()->popup(anchor, title, strong, color, detail);
    }
};
VoiceModeSwitcher *switcher() { static QPointer<VoiceModeSwitcher> instance; if (!instance) instance = new VoiceModeSwitcher; return instance; }

} // namespace

VoiceMode currentVoiceMode() {
    ModeCache &cache = modeCache();
    if (cache.checked.isValid() && cache.checked.elapsed() < 1000) return cache.mode;
    cache.checked.start();
    const QString path = settingsPath();
    const QFileInfo info(path);
    if (path.isEmpty() || !info.exists()) return cache.mode;
    if (info.lastModified() == cache.stamp && cache.mode != VoiceMode::Unknown) return cache.mode;
    // 3.7.13：读取成功才记下文件时间；恰逢客户端写入而读取失败时，下一次（约 1 秒后）重试，不会一直停在旧模式
    const VoiceMode mode = readVoiceMode(path);
    if (mode != VoiceMode::Unknown) { cache.mode = mode; cache.stamp = info.lastModified(); }
    return cache.mode;
}

QString voiceModeName(VoiceMode mode) {
    switch (mode) {
    case VoiceMode::PushToTalk: return QStringLiteral("按键通话");
    case VoiceMode::VoiceActivation: return QStringLiteral("语音感应");
    case VoiceMode::Continuous: return QStringLiteral("持续通话");
    default: return QString();
    }
}
QString voiceModeShortName(VoiceMode mode) {
    switch (mode) {
    case VoiceMode::PushToTalk: return QStringLiteral("按键");
    case VoiceMode::VoiceActivation: return QStringLiteral("感应");
    case VoiceMode::Continuous: return QStringLiteral("持续");
    default: return QStringLiteral("模式");
    }
}
QString voiceModeHint(VoiceMode mode) {
    switch (mode) {
    case VoiceMode::PushToTalk: return QStringLiteral("按住热键说话");
    case VoiceMode::VoiceActivation: return QStringLiteral("检测到声音自动发送");
    case VoiceMode::Continuous: return QStringLiteral("麦克风一直发送");
    default: return QString();
    }
}
QColor voiceModeColor(VoiceMode mode) {
    const ThemeColors &c = themeColors();
    switch (mode) {
    case VoiceMode::PushToTalk: return c.accent;
    case VoiceMode::VoiceActivation: return c.talk;
    case VoiceMode::Continuous: return c.warn;
    default: return c.muted;
    }
}
QString voiceModeIconPaths(VoiceMode mode) {
    switch (mode) {
    case VoiceMode::VoiceActivation: return QStringLiteral("<path d='M3 12h1.5M6.5 9v6M10 5.5v13M13.5 8v8M17 10v4M20.5 12h.01'/>");
    case VoiceMode::Continuous: return QStringLiteral("<rect x='9' y='3.5' width='6' height='10.5' rx='3'/><path d='M5.5 11a6.5 6.5 0 0 0 13 0M12 17.5V20.5'/>");
    default: return QStringLiteral("<rect x='3' y='7' width='18' height='11' rx='2.5'/><path d='M7 11h.01M10.5 11h.01M14 11h.01M17.5 11h.01M8 14.5h8'/>");
    }
}

void toggleVoiceMode(QWidget *anchor) { switcher()->start(anchor); }
bool voiceModeSwitching() { return switcher()->busy(); }

// ---------- 竖栏模式按钮 ----------
class VoiceModeRailButton final : public QWidget {
public:
    explicit VoiceModeRailButton(QWidget *parent) : QWidget(parent) {
        setObjectName(QStringLiteral("MacLightVoiceModeButton"));
        setFixedSize(40, 48);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        poll.setInterval(1000);
        QObject::connect(&poll, &QTimer::timeout, this, [this] { refresh(); });
        poll.start();
        if (!voiceModeShortcutEnabled()) hide();
        refresh();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QColor color = voiceModeColor(mode);
        const QRectF box = QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5);
        if (underMouse()) { painter.setPen(QPen(withAlpha(color, 200), 2)); painter.setBrush(Qt::NoBrush); painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12); }
        painter.setPen(QPen(withAlpha(color, 90), 1));
        painter.setBrush(withAlpha(color, voiceModeSwitching() ? 70 : 42));
        painter.drawRoundedRect(box, 11, 11);
        painter.drawPixmap(QRect((width() - 18) / 2, 8, 18, 18), strokePixmap(voiceModeIconPaths(mode), color, 18, devicePixelRatioF()));
        QFont small = font(); small.setPixelSize(10); small.setBold(true);
        painter.setFont(small); painter.setPen(color);
        painter.drawText(QRect(0, 28, width(), 14), Qt::AlignCenter, voiceModeShortName(mode));
    }
    void enterEvent(QEvent *event) override { update(); QWidget::enterEvent(event); }
    void leaveEvent(QEvent *event) override { update(); QWidget::leaveEvent(event); }
    void mousePressEvent(QMouseEvent *event) override { event->accept(); }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (event->button() != Qt::LeftButton || !rect().contains(event->pos())) return;
        toggleVoiceMode(this);
        update();
        // 切换完成后立即刷新（不等待轮询）
        QTimer::singleShot(250, this, [this] { refresh(true); });
        QTimer::singleShot(800, this, [this] { refresh(true); });
    }
private:
    VoiceMode mode = VoiceMode::Unknown;
    QTimer poll;
    void refresh(bool force = false) {
        if (!voiceModeShortcutEnabled()) return;   // 开关关闭时不读取配置
        const VoiceMode now = currentVoiceMode();
        if (now == mode && !force) return;
        mode = now;
        const VoiceMode next = mode == VoiceMode::PushToTalk ? VoiceMode::VoiceActivation : VoiceMode::PushToTalk;
        setToolTip(mode == VoiceMode::Unknown ? QStringLiteral("单击切换为 %1").arg(voiceModeName(next))
                                              : QStringLiteral("当前：%1\n单击切换为 %2").arg(voiceModeName(mode), voiceModeName(next)));
        update();
    }
};

// ---------- 语音中心状态行的模式标签（彩色标签 + 简短说明）----------
class VoiceModeChip final : public QWidget {
public:
    explicit VoiceModeChip(QWidget *parent) : QWidget(parent) { setFixedHeight(20); setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed); }
    void setMode(VoiceMode value) {
        mode = value;
        relayout();
    }
    // 空间不够时只显示彩色图标圆点（悬停可看完整名称）
    void setCompact(bool value) { if (compact == value) return; compact = value; relayout(); }
    int fullWidth() const { QFont f = font(); f.setPixelSize(11); f.setBold(true); return QFontMetrics(f).horizontalAdvance(voiceModeName(mode)) + 34; }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QColor color = voiceModeColor(mode);
        painter.setPen(QPen(withAlpha(color, 110), 1));
        painter.setBrush(withAlpha(color, 38));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), height() / 2.0, height() / 2.0);
        if (compact) { painter.drawPixmap(QRect((width() - 13) / 2, (height() - 13) / 2, 13, 13), strokePixmap(voiceModeIconPaths(mode), color, 13, devicePixelRatioF(), 2)); return; }
        painter.drawPixmap(QRect(8, (height() - 13) / 2, 13, 13), strokePixmap(voiceModeIconPaths(mode), color, 13, devicePixelRatioF(), 2));
        QFont f = font(); f.setPixelSize(11); f.setBold(true);
        painter.setFont(f); painter.setPen(color);
        painter.drawText(QRect(25, 0, width() - 27, height()), Qt::AlignVCenter | Qt::AlignLeft, voiceModeName(mode));
    }
private:
    VoiceMode mode = VoiceMode::Unknown;
    bool compact = false;
    void relayout() { setFixedWidth(compact ? 26 : fullWidth()); setToolTip(voiceModeName(mode)); update(); }
};

class VoiceModeStatusTag final : public QWidget {
public:
    explicit VoiceModeStatusTag(QWidget *parent) : QWidget(parent) {
        setObjectName(QStringLiteral("MacLightVoiceModeTag"));
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(6);
        // 不让内部布局锁住最小宽度：宽度不够时由 fit() 切换为只显示图标
        row->setSizeConstraint(QLayout::SetNoConstraint);
        chip = new VoiceModeChip(this);
        hint = new QLabel(this);
        hint->setObjectName(QStringLiteral("MacLightVoiceModeHint"));
        // 宽度不够时说明文字先被压缩，标签本身始终完整
        hint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        hint->setMinimumWidth(0);
        row->addWidget(chip);
        row->addWidget(hint, 1);
        poll.setInterval(700);
        QObject::connect(&poll, &QTimer::timeout, this, [this] { refresh(); });
        poll.start();
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        refresh();
    }
    QSize sizeHint() const override { return QSize(chip->fullWidth() + 6 + hint->sizeHint().width(), 20); }
    QSize minimumSizeHint() const override { return QSize(26, 20); }
protected:
    void resizeEvent(QResizeEvent *event) override { QWidget::resizeEvent(event); fit(); }
private:
    // 先省掉说明文字，再不够就只显示图标
    void fit() {
        if (!chip || !hint) return;
        chip->setCompact(width() < chip->fullWidth());
        const bool showHint = shown != VoiceMode::Unknown && width() >= chip->fullWidth() + 6 + hint->sizeHint().width();
        if (hint->isHidden() == showHint) hint->setVisible(showHint);
    }
public:
    // 显示条件：已连接且快捷切换开关开启
    void setConnected(bool value) { connected = value; applyVisibility(); }
    void applyVisibility() {
        const bool want = connected && voiceModeShortcutEnabled();
        if (want) refresh();
        if (isHidden() == want) setVisible(want);
    }
private:
    VoiceModeChip *chip = nullptr;
    QLabel *hint = nullptr;
    VoiceMode shown = VoiceMode::Unknown;
    quint64 revision = 0;
    QTimer poll;
    bool connected = false;
    void refresh() {
        if (!voiceModeShortcutEnabled()) return;   // 开关关闭时不读取配置
        const VoiceMode now = currentVoiceMode();
        chip->setVisible(now != VoiceMode::Unknown);
        if (now == shown && revision == themeRevision()) return;
        shown = now; revision = themeRevision();
        chip->setMode(now);
        hint->setText(voiceModeHint(now));
        hint->setStyleSheet(QStringLiteral("QLabel#MacLightVoiceModeHint{color:%1;font-size:11px;background:transparent;}").arg(themeColors().faint.name()));
        updateGeometry();
        fit();
    }
};

// ---------- 「设置 → 输入」标题栏的快捷切换开关（效果图 15）----------
// 两行文字（名称 + 随状态变化的说明）+ 滑动开关，放在标题栏原「输入」图标左侧；只在「输入」页显示。
class VoiceModeShortcutSwitch final : public QWidget {
public:
    explicit VoiceModeShortcutSwitch(QWidget *parent) : QWidget(parent) {
        setObjectName(QStringLiteral("MacLightVoiceModeShortcut"));
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setToolTip(QStringLiteral("打开后，主界面左下角齿轮上方出现「按键通话 / 语音感应」一键切换按钮，已连接处显示当前模式。\n关闭后恢复为普通界面。立即生效，不用重启。"));
        resize(sizeHint());
    }
    QSize sizeHint() const override {
        const int text = qMax(QFontMetrics(titleFont()).horizontalAdvance(title()) + 20,
                              qMax(QFontMetrics(subFont()).horizontalAdvance(subtitle(true)), QFontMetrics(subFont()).horizontalAdvance(subtitle(false))));
        return QSize(text + 10 + 34 + 2, 36);
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const ThemeColors &c = themeColors();
        const bool on = voiceModeShortcutEnabled();
        // 滑动开关
        const QRectF track(width() - 36, (height() - 18) / 2.0, 34, 18);
        const QColor trackColor = on ? (underMouse() ? c.accentHover : c.accent) : c.surface2;
        painter.setPen(QPen(on ? trackColor : c.border, 1));
        painter.setBrush(trackColor);
        painter.drawRoundedRect(track.adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
        painter.setPen(Qt::NoPen);
        painter.setBrush(on ? QColor(Qt::white) : c.muted);
        painter.drawEllipse(QRectF(on ? track.right() - 15 : track.left() + 3, track.top() + 3, 12, 12));
        // 文字右对齐到开关左侧
        const int right = width() - 36 - 10;
        painter.setFont(titleFont());
        painter.setPen(on ? c.text : c.text2);
        const int titleWidth = QFontMetrics(titleFont()).horizontalAdvance(title());
        painter.drawText(QRect(right - titleWidth, 1, titleWidth, 18), Qt::AlignVCenter | Qt::AlignRight, title());
        painter.drawPixmap(QRect(right - titleWidth - 20, 3, 14, 14),
                           strokePixmap(QStringLiteral("<path d='M7 7h11l-3-3M17 17H6l3 3'/>"), on ? c.accent : c.muted, 14, devicePixelRatioF(), 2));
        painter.setFont(subFont());
        painter.setPen(c.faint);
        painter.drawText(QRect(0, 19, right, 16), Qt::AlignVCenter | Qt::AlignRight, subtitle(on));
    }
    void enterEvent(QEvent *event) override { update(); QWidget::enterEvent(event); }
    void leaveEvent(QEvent *event) override { update(); QWidget::leaveEvent(event); }
    void mousePressEvent(QMouseEvent *event) override { event->accept(); }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (event->button() != Qt::LeftButton || !rect().contains(event->pos())) return;
        setVoiceModeShortcutEnabled(!voiceModeShortcutEnabled());
    }
private:
    static QString title() { return QStringLiteral("快捷切换按钮"); }
    static QString subtitle(bool on) { return on ? QStringLiteral("主界面显示「按键通话 / 语音感应」切换") : QStringLiteral("已关闭 · 普通界面"); }
    QFont titleFont() const { QFont f = font(); f.setPixelSize(13); f.setBold(true); return f; }
    QFont subFont() const { QFont f = font(); f.setPixelSize(11); return f; }
};

// 原选项窗口每次打开都是新对象：在其显示时把开关放进标题栏，并跟随当前页显示或隐藏
class ShortcutHeaderInstaller final : public QObject {
public:
    ShortcutHeaderInstaller() : QObject(qApp) { setObjectName(QStringLiteral("maclightVoiceModeShortcutInstaller")); qApp->installEventFilter(this); }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::Show && watched->isWidgetType() && watched->inherits("OptionsDialog"))
            install(static_cast<QWidget *>(watched));
        else if (event->type() == QEvent::Resize && watched->objectName() == QLatin1String("HeadlineLabel") && watched->isWidgetType())
            place(static_cast<QWidget *>(watched));
        return false;
    }
private:
    void install(QWidget *dialog) {
        QWidget *head = dialog->findChild<QWidget *>(QStringLiteral("HeadlineLabel"));
        auto *stack = dialog->findChild<QStackedWidget *>(QString(), Qt::FindDirectChildrenOnly);
        if (!head || !stack || head->findChild<QWidget *>(QStringLiteral("MacLightVoiceModeShortcut"))) return;
        auto *button = new VoiceModeShortcutSwitch(head);
        head->installEventFilter(this);
        const QPointer<QWidget> guardedHead(head);
        const QPointer<QStackedWidget> guardedStack(stack);
        auto sync = [this, guardedHead, guardedStack] {
            if (!guardedHead || !guardedStack) return;
            auto *button = guardedHead->findChild<QWidget *>(QStringLiteral("MacLightVoiceModeShortcut"));
            if (!button) return;
            QWidget *page = guardedStack->currentWidget();
            // 「输入」页含原按键通话单选项
            button->setVisible(page && page->findChild<QRadioButton *>(QStringLiteral("radioButtonPTT")));
            place(guardedHead);
        };
        QObject::connect(stack, &QStackedWidget::currentChanged, button, sync);
        sync();
        QTimer::singleShot(0, button, sync);   // 首次显示时标题栏尚未排版，排版后再定位一次
    }
    // 定位到标题栏右侧图标的左边，保留原图标
    void place(QWidget *head) {
        auto *button = head->findChild<QWidget *>(QStringLiteral("MacLightVoiceModeShortcut"));
        if (!button) return;
        int iconLeft = head->width() - 8;
        for (QLabel *label : head->findChildren<QLabel *>(QString(), Qt::FindDirectChildrenOnly)) {
            if (label->objectName().startsWith(QStringLiteral("OptionsHeadline")) || label->isHidden()) continue;
            if (label->geometry().left() > head->width() / 2) iconLeft = qMin(iconLeft, label->geometry().left());
        }
        button->resize(button->sizeHint());
        button->move(iconLeft - 14 - button->width(), (head->height() - button->height()) / 2);
        button->raise();
    }
};
void ensureShortcutInstaller() { static QPointer<ShortcutHeaderInstaller> instance; if (!instance && qApp) instance = new ShortcutHeaderInstaller; }

QWidget *createVoiceModeRailButton(QWidget *parent) { ensureShortcutInstaller(); return new VoiceModeRailButton(parent); }
QWidget *createVoiceModeStatusTag(QWidget *parent) { ensureShortcutInstaller(); return new VoiceModeStatusTag(parent); }

bool voiceModeShortcutEnabled() { return shortcutState().enabled; }

void setVoiceModeShortcutEnabled(bool enabled) {
    ShortcutState &state = shortcutState();
    if (state.enabled == enabled) return;
    state.enabled = enabled;
    const QString path = shortcutFile();
    if (!path.isEmpty()) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly)) {
            QJsonObject object;
            object.insert(QStringLiteral("shortcutEnabled"), enabled);
            file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
            file.commit();
        }
    }
    // 立即生效：竖栏按钮、模式标签、标题栏开关
    for (QWidget *widget : QApplication::allWidgets()) {
        if (auto *button = dynamic_cast<VoiceModeRailButton *>(widget)) { if (button->isHidden() == enabled) button->setVisible(enabled); }
        else if (auto *tag = dynamic_cast<VoiceModeStatusTag *>(widget)) tag->applyVisibility();
        else if (widget->objectName() == QLatin1String("MacLightVoiceModeShortcut")) widget->update();
    }
    if (!enabled) toast()->hide();
}

void setVoiceModeStatusTagConnected(QWidget *tag, bool connected) {
    if (auto *statusTag = dynamic_cast<VoiceModeStatusTag *>(tag)) statusTag->setConnected(connected);
}
