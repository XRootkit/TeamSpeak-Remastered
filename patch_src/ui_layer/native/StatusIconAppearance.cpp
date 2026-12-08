#include "StatusIconAppearance.h"

#include <QtCore/QEvent>
#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtWidgets/QApplication>
#include <QtWidgets/QSystemTrayIcon>
#include <QtWidgets/QWidget>

#include <utility>

namespace {

class StatusIconController;
QPointer<StatusIconController> controller;

bool supportedRole(const QString &role)
{
    // 此集合逐项对应原客户端托盘函数选择的角色，保留所有原生派生状态。
    static const QSet<QString> roles = {
        QStringLiteral("PLAYER_OFF"), QStringLiteral("PLAYER_ON"),
        QStringLiteral("PLAYER_COMMANDER_OFF"), QStringLiteral("PLAYER_COMMANDER_ON"),
        QStringLiteral("PLAYER_WHISPER"), QStringLiteral("INPUT_MUTED"),
        QStringLiteral("HARDWARE_INPUT_MUTED"), QStringLiteral("OUTPUT_MUTED"),
        QStringLiteral("HARDWARE_OUTPUT_MUTED"), QStringLiteral("AWAY")
    };
    return roles.contains(role);
}

class StatusIconController final : public QObject {
public:
    explicit StatusIconController(QObject *parent) : QObject(parent)
    {
        timer.setParent(this);
        timer.setInterval(40);
        timer.setTimerType(Qt::PreciseTimer);
        connect(&timer, &QTimer::timeout, this, [this] { refresh(); });
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { stop(); });
        qApp->installEventFilter(this);
    }

    ~StatusIconController() override
    {
        if (controller == this) controller = nullptr;
    }

    void configure(QWidget *window, const QIcon &fallback,
                   StatusIconRoleResolver resolver, StatusIconFactory factory)
    {
        ++generation;
        mainWindow = window;
        fallbackIcon = fallback;
        resolveRole = std::move(resolver);
        makeIcon = std::move(factory);
        trays.clear();
        stopped = false;
        discoveryPending = true;
        timer.start();
        refresh();
    }

    QIcon windowIcon(const QIcon &fallback) const
    {
        return activeTray && !activeIcon.isNull() ? activeIcon : fallback;
    }

    void stop()
    {
        ++generation;
        stopped = true;
        timer.stop();
        resolveRole = {};
        makeIcon = {};
        activeTray = nullptr;
        activeIcon = QIcon();
        trays.clear();
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        Q_UNUSED(object);
        if (!stopped && event->type() == QEvent::ChildAdded) discoveryPending = true;
        return false;
    }

private:
    struct TrayEntry {
        QPointer<QSystemTrayIcon> tray;
        QIcon paintedIcon;
        qint64 observedKey = 0;
        bool observed = false;
    };

    QPointer<QWidget> mainWindow;
    QList<TrayEntry> trays;
    QPointer<QSystemTrayIcon> activeTray;
    QIcon activeIcon;
    QIcon fallbackIcon;
    StatusIconRoleResolver resolveRole;
    StatusIconFactory makeIcon;
    QTimer timer;
    quint64 generation = 0;
    bool stopped = false;
    bool refreshing = false;
    bool discoveryPending = true;

    void discover()
    {
        discoveryPending = false;
        QSet<QSystemTrayIcon *> found;
        auto collect = [&found](QObject *root) {
            if (!root) return;
            const auto children = root->findChildren<QSystemTrayIcon *>();
            // 仅接受原客户端类，避免插件自建托盘图标被当作当前客户端状态。
            for (auto *tray : children) if (tray->inherits("TrayIcon")) found.insert(tray);
        };
        // 原 TrayIcon 以主窗口为父对象；同时检查应用子树，兼容原对象的常规重建。
        collect(mainWindow);
        collect(qApp);
        for (auto *tray : found) {
            bool known = false;
            for (const auto &entry : trays) known = known || entry.tray == tray;
            if (!known) trays.append(TrayEntry{tray, QIcon(), 0, false});
        }
    }

    void refresh()
    {
        if (stopped || refreshing || !qApp || QCoreApplication::closingDown()
            || !resolveRole || !makeIcon) return;
        QScopedValueRollback<bool> guard(refreshing, true);
        const quint64 stamp = generation;
        if (discoveryPending) discover();
        QPointer<QSystemTrayIcon> selected;
        QIcon selectedIcon;
        for (int index = trays.size() - 1; index >= 0; --index) {
            TrayEntry entry = trays.at(index);
            const QPointer<QSystemTrayIcon> tray = entry.tray;
            if (!tray) {
                trays.removeAt(index);
                continue;
            }
            const QIcon source = tray->icon();
            if (!entry.observed || source.cacheKey() != entry.observedKey) {
                const auto resolver = resolveRole;
                const QString role = resolver(source);
                if (stopped || generation != stamp) return;
                if (!tray) { trays.removeAt(index); continue; }
                const auto factory = makeIcon;
                // 无法识别的原图像（未连接、连接中等）统一显示“未连接”图标，不会被推断成在线
                entry.paintedIcon = factory(supportedRole(role) ? role : QString());
                if (stopped || generation != stamp) return;
                if (!tray) { trays.removeAt(index); continue; }
                entry.observed = true;
                entry.observedKey = source.cacheKey();
                // 未识别的原图像保持原样，禁止把断线或其他特殊图像推断成在线。
                if (!entry.paintedIcon.isNull()
                    && entry.paintedIcon.cacheKey() != source.cacheKey()) {
                    tray->setIcon(entry.paintedIcon);
                    if (stopped || generation != stamp) return;
                    if (!tray) { trays.removeAt(index); continue; }
                    entry.observedKey = entry.paintedIcon.cacheKey();
                }
                trays[index] = entry;
            }
            if (!selected) {
                selected = tray;
                selectedIcon = entry.paintedIcon.isNull() ? source : entry.paintedIcon;
            }
        }
        activeTray = selected;
        activeIcon = selectedIcon;
        const QIcon current = windowIcon(fallbackIcon);
        if (!current.isNull()) {
            if (qApp->windowIcon().cacheKey() != current.cacheKey()) qApp->setWindowIcon(current);
            if (stopped || generation != stamp) return;
            if (mainWindow && mainWindow->windowIcon().cacheKey() != current.cacheKey()) mainWindow->setWindowIcon(current);
        }
    }
};

} // 命名空间

void installStatusIconAppearance(QWidget *mainWindow, const QIcon &fallback,
                                 StatusIconRoleResolver resolveRole, StatusIconFactory makeIcon)
{
    if (!qApp || QThread::currentThread() != qApp->thread() || !mainWindow) return;
    if (!controller) controller = new StatusIconController(qApp);
    controller->configure(mainWindow, fallback, std::move(resolveRole), std::move(makeIcon));
}

QIcon statusWindowIcon(const QIcon &fallback)
{
    return controller ? controller->windowIcon(fallback) : fallback;
}

void stopStatusIconAppearance()
{
    if (controller) controller->stop();
}
