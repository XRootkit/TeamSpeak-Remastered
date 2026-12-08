#include "PresentationLayout.h"
#include <QtCore/QtMath>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QScreen>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLayout>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QToolBar>

namespace {
int bounded(const QJsonObject &object, const char *key, int fallback, int minimum, int maximum) {
    return qBound(minimum, object.value(QLatin1String(key)).toInt(fallback), maximum);
}
}

void applyPresentationLayout(QMainWindow *window, const QJsonObject &configuration) {
    if (!window || !window->isVisible() || window->property("maclightPresentationLayoutReady").toBool()) return;
    const auto chrome = configuration.value(QStringLiteral("mainWindow")).toObject();
    const auto panels = configuration.value(QStringLiteral("mainPanels")).toObject();
    if (window->menuWidget()) window->menuWidget()->setFixedHeight(bounded(chrome, "menuHeight", 34, 28, 48));
    for (QToolBar *bar : window->findChildren<QToolBar *>()) {
        bar->setIconSize(QSize(24, 24));
        if (bar->orientation() == Qt::Horizontal) bar->setMinimumHeight(bounded(chrome, "toolbarHeight", 58, 42, 76));
        // 原生动作、顺序、菜单和浮动能力继续由原客户端管理。
        if (bar->layout()) bar->layout()->setContentsMargins(10, 6, 10, 6);
    }
    if (auto *status = window->findChild<QStatusBar *>()) status->setFixedHeight(bounded(chrome, "statusHeight", 30, 24, 40));
    auto *central = qobject_cast<QSplitter *>(window->centralWidget());
    if (central) {
        central->setContentsMargins(16, 14, 16, 12);
        central->setHandleWidth(bounded(panels, "panelGap", 14, 6, 24));
        for (const char *name : {"MainWindowServerTabsWidget", "MainWindowChatWidget"}) {
            if (auto *container = window->findChild<QWidget *>(QString::fromLatin1(name))) {
                if (container->layout()) {
                    container->layout()->setContentsMargins(0, 0, 0, 0);
                    container->layout()->setSpacing(8);
                }
            }
        }
        central->setStretchFactor(0, 21);
        central->setStretchFactor(1, 10);
    }
    if (!window->isMaximized() && !window->isFullScreen()) {
        QScreen *screen = window->windowHandle() ? window->windowHandle()->screen() : QApplication::primaryScreen();
        const QSize wanted(bounded(chrome, "width", 1360, 900, 1800), bounded(chrome, "height", 940, 640, 1300));
        // 按当前屏幕工作区限制逻辑尺寸，不按物理像素拉伸界面。
        QSize usable = screen ? screen->availableGeometry().size() - QSize(24, 56) : wanted;
        usable.setWidth(qMax(640, usable.width()));
        usable.setHeight(qMax(480, usable.height()));
        window->resize(qMin(wanted.width(), usable.width()), qMin(wanted.height(), usable.height()));
    }
    if (window->layout()) window->layout()->activate();
    if (central && central->count() == 2) {
        const int available = qMax(1, central->height() - central->handleWidth() - 26);
        const qreal ratio = qBound(qreal(1.2), panels.value(QStringLiteral("topToChatFlexRatio")).toDouble(2.1), qreal(4));
        const int top = qRound(available * ratio / (ratio + 1));
        central->setSizes(QList<int>{top, available - top});
    }
    window->setProperty("maclightPresentationLayoutReady", true);
}

void fitPresentationWindow(QWidget *window) {
    if (!window || !window->isWindow() || !window->isVisible() || window->isMinimized()
        || window->isMaximized() || window->isFullScreen() || window->windowType() == Qt::Popup
        || window->windowType() == Qt::ToolTip || window->property("maclightPresentationFitQueued").toBool()) return;
    QScreen *screen = window->windowHandle() ? window->windowHandle()->screen() : QApplication::primaryScreen();
    if (!screen) return;
    const QRect work = screen->availableGeometry();
    const QString key = screen->name() + QLatin1Char('|') + QString::number(window->devicePixelRatioF(), 'f', 3)
        + QLatin1Char('|') + QString::number(work.x()) + QLatin1Char(',') + QString::number(work.y())
        + QLatin1Char(',') + QString::number(work.width()) + QLatin1Char(',') + QString::number(work.height())
        + QLatin1Char('|') + QString::number(window->width()) + QLatin1Char(',') + QString::number(window->height());
    if (window->property("maclightPresentationFitKey").toString() == key) return;
    window->setProperty("maclightPresentationFitQueued", true);
    const QPointer<QWidget> guarded = window;
    // 等待原窗口框与字体布局稳定，再使用同一套Qt逻辑坐标核对工作区。
    QTimer::singleShot(120, window, [guarded, key] {
        if (!guarded) return;
        guarded->setProperty("maclightPresentationFitQueued", false);
        if (!guarded->isVisible() || guarded->isMinimized() || guarded->isMaximized() || guarded->isFullScreen()) return;
        QScreen *current = guarded->windowHandle() ? guarded->windowHandle()->screen() : QApplication::primaryScreen();
        if (!current) return;
        const QRect available = current->availableGeometry();
        QRect frame = guarded->frameGeometry();
        if (guarded->inherits("MainWindow") && (frame.width() > available.width() || frame.height() > available.height())) {
            const QSize overhead = frame.size() - guarded->size();
            guarded->resize(qMax(1, qMin(guarded->width(), available.width() - overhead.width())),
                qMax(1, qMin(guarded->height(), available.height() - overhead.height())));
            if (guarded->layout()) guarded->layout()->activate();
            frame = guarded->frameGeometry();
        }
        const int maxLeft = qMax(available.left(), available.right() - frame.width() + 1);
        const int maxTop = qMax(available.top(), available.bottom() - frame.height() + 1);
        const QPoint target(qBound(available.left(), frame.left(), maxLeft), qBound(available.top(), frame.top(), maxTop));
        if (target != frame.topLeft()) guarded->move(guarded->pos() + target - frame.topLeft());
        guarded->setProperty("maclightPresentationFitKey", key);
        guarded->setProperty("maclightPresentationFitsWorkArea", available.contains(guarded->frameGeometry()));
    });
}
