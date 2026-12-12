// 开发期探针：只在构建时设置环境变量 MACLIGHT_DEV_PROBE 才会编入，正式发布的 DLL 不包含。
// 运行时读取 %MACLIGHT_PROBE_DIR%\cmd.txt 中的命令（每行一条），结果写入同目录 out.txt，截图写入同目录。
// 命令：
//   shot <名字>              主窗口截图，并把当前弹出的菜单/对话框按屏幕位置叠加上去
//   click <x> <y> [right]    在主窗口坐标处发送左键单击（right 为右键菜单事件）；若该点落在弹出窗口内则发给弹出窗口
//   hover <x> <y>            在主窗口坐标处模拟鼠标移入并移动
//   trigger <文字前缀>        触发任意文字以此开头的菜单动作
//   dumpbm                   导出书签窗口的书签树数据与控件
//   dumpmenubar              导出菜单栏与图标层状态
//   close-popups             关闭所有弹出菜单
#include "DevProbe.h"
#include "BookmarkData.h"

#include <QtCore/QDir>
#include <QtCore/QPointer>
#include <QtCore/QFile>
#include <QtCore/QMimeData>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QScreen>
#include <QtWidgets/QWidgetAction>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QAction>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QApplication>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QTreeView>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTextEdit>
#include <QtCore/QMetaProperty>
#include <QtCore/QSet>
#include <QtSql/QSqlDatabase>
#include <QtSql/QSqlError>
#include <QtSql/QSqlQuery>
#include <QtSql/QSqlRecord>
#include <QtWidgets/QAbstractScrollArea>
#include <QtWidgets/QScrollBar>

#include <functional>
#include <algorithm>
#include <QtCore/QHash>

namespace {

// 开发探针：统计各控件收到的重绘、样式与布局类事件（定位闪烁）
class EventCounter final : public QObject {
public:
    using QObject::QObject;
    QHash<QString, int> counts;
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        const char *kind = nullptr;
        switch (event->type()) {
        case QEvent::Paint: kind = "Paint"; break;
        case QEvent::Polish: kind = "Polish"; break;
        case QEvent::StyleChange: kind = "StyleChange"; break;
        case QEvent::LayoutRequest: kind = "LayoutRequest"; break;
        case QEvent::PaletteChange: kind = "PaletteChange"; break;
        case QEvent::Resize: kind = "Resize"; break;
        case QEvent::Move: kind = "Move"; break;
        case QEvent::Show: kind = "Show"; break;
        case QEvent::Hide: kind = "Hide"; break;
        case QEvent::ZOrderChange: kind = "ZOrderChange"; break;
        default: return false;
        }
        if (!watched->isWidgetType()) return false;
        auto *w = static_cast<QWidget *>(watched);
        const QWidget *top = w->window();
        counts[QStringLiteral("%1  %2#%3  (窗口 %4)").arg(QLatin1String(kind), QLatin1String(w->metaObject()->className()), w->objectName(),
            QLatin1String(top ? top->metaObject()->className() : ""))]++;
        return false;
    }
};

QMainWindow *mainWindow() {
    for (QWidget *w : QApplication::topLevelWidgets()) if (w->inherits("MainWindow") && w->isVisible()) return qobject_cast<QMainWindow *>(w);
    return nullptr;
}

class DevProbe final : public QObject {
public:
    explicit DevProbe(const QString &directory) : QObject(qApp), dir(directory) {
        setObjectName(QStringLiteral("maclightDevProbe"));
        QDir().mkpath(dir);
        auto *timer = new QTimer(this);
        timer->setInterval(300);
        connect(timer, &QTimer::timeout, this, [this] { poll(); });
        timer->start();
    }
private:
    QString dir;
    EventCounter *counter = nullptr;
    QTextStream *out = nullptr;

    void poll() {
        QFile file(dir + QStringLiteral("/cmd.txt"));
        if (!file.exists() || !file.open(QIODevice::ReadOnly | QIODevice::Text)) return;
        const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        file.close();
        file.remove();
        QFile result(dir + QStringLiteral("/out.txt"));
        if (!result.open(QIODevice::Append | QIODevice::Text)) return;
        QTextStream stream(&result);
        stream.setCodec("UTF-8");
        out = &stream;
        for (QString line : lines) {
            line = line.trimmed();
            if (line.isEmpty()) continue;
            stream << "> " << line << "\n";
            run(line);
            QCoreApplication::processEvents();
        }
        stream << "done\n";
        out = nullptr;
    }

    void run(const QString &line) {
        const QStringList parts = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        const QString command = parts.value(0);
        QMainWindow *main = mainWindow();
        if (command == QLatin1String("shot")) shot(parts.value(1, QStringLiteral("shot")));
        else if (command == QLatin1String("geo") && main) {
            // geo <对象名>：输出主窗口内同名控件的位置、尺寸、建议尺寸与最小尺寸（窗口坐标）
            for (QWidget *w : main->findChildren<QWidget *>(parts.value(1))) {
                const QPoint at = w->mapTo(main, QPoint());
                *out << w->metaObject()->className() << " visible=" << w->isVisible() << " at=" << at.x() << "," << at.y() << " size=" << w->width() << "x" << w->height()
                     << " hint=" << w->sizeHint().width() << " min=" << w->minimumSizeHint().width() << "/" << w->minimumWidth() << "\n";
            }
        }
        else if (command == QLatin1String("evcount")) {
            // evcount start：开始统计；evcount stop [N]：输出期间各控件收到的重绘/样式/布局事件次数（前 N 名）
            if (parts.value(1) == QLatin1String("start")) {
                if (!counter) { counter = new EventCounter(this); }
                counter->counts.clear(); qApp->installEventFilter(counter); *out << "开始统计\n";
            } else if (counter) {
                qApp->removeEventFilter(counter);
                QList<QPair<int, QString>> rows;
                for (auto it = counter->counts.cbegin(); it != counter->counts.cend(); ++it) rows.append({it.value(), it.key()});
                std::sort(rows.begin(), rows.end(), [](const QPair<int, QString> &a, const QPair<int, QString> &b) { return a.first > b.first; });
                const int limit = parts.value(2, QStringLiteral("40")).toInt();
                for (int i = 0; i < rows.size() && i < limit; ++i) *out << rows[i].first << "  " << rows[i].second << "\n";
            }
        }
        else if (command == QLatin1String("grabmenu")) {
            // 截取屏幕上可见菜单所在区域的真实像素（含系统窗口区域裁切），并报告菜单尺寸与布局建议尺寸
            for (QWidget *w : QApplication::topLevelWidgets()) {
                auto *menu = qobject_cast<QMenu *>(w);
                if (!menu || !menu->isVisible()) continue;
                const QRect frame = menu->frameGeometry().adjusted(-16, -16, 16, 16);
                QScreen *screen = menu->screen();
                if (!screen) continue;
                const QRect local = frame.translated(-screen->geometry().topLeft());
                screen->grabWindow(0, local.x(), local.y(), local.width(), local.height()).save(dir + QStringLiteral("/%1.png").arg(parts.value(1, QStringLiteral("grabmenu"))));
                *out << menu->metaObject()->className() << " geo=" << menu->x() << "," << menu->y() << " " << menu->width() << "x" << menu->height()
                     << " hint=" << menu->sizeHint().width() << "x" << menu->sizeHint().height() << " mask=" << menu->mask().boundingRect().width() << "x" << menu->mask().boundingRect().height()
                     << " font=" << menu->font().pointSizeF() << "/" << menu->font().pixelSize() << " ss=" << menu->styleSheet().size() << "\n";
                for (QAction *action : menu->actions()) if (auto *wa = qobject_cast<QWidgetAction *>(action)) if (QWidget *row = wa->defaultWidget()) if (row->isVisible())
                    *out << "  行 " << row->metaObject()->className() << " w=" << row->width() << " hint=" << row->sizeHint().width() << "\n";
            }
        }
        else if (command == QLatin1String("click") && main) click(main, QPoint(parts.value(1).toInt(), parts.value(2).toInt()), parts.value(3) == QLatin1String("right"));
        else if (command == QLatin1String("hover") && main) hover(main, QPoint(parts.value(1).toInt(), parts.value(2).toInt()));
        else if (command == QLatin1String("trigger")) trigger(line.mid(8).trimmed());
        else if (command == QLatin1String("dumpbm")) dumpBookmarks(parts.value(1, QStringLiteral("localTreeView")));
        else if (command == QLatin1String("widgets")) listWidgets(parts.value(1));
        else if (command == QLatin1String("bmcopy")) copyToRemote();
        else if (command == QLatin1String("dumpmenu")) dumpMenu(line.mid(9).trimmed());
        else if (command == QLatin1String("dumptabs")) dumpTabs();
        else if (command == QLatin1String("findobj")) findObjects(parts.value(1));
        else if (command == QLatin1String("sql")) runSql(line.mid(4).trimmed());
        else if (command == QLatin1String("enter")) { bool done = false; for (QWidget *w : QApplication::allWidgets()) if (auto *edit = qobject_cast<QLineEdit *>(w)) if (edit->objectName() == parts.value(1) && edit->isVisible()) { Q_EMIT edit->returnPressed(); done = true; break; } *out << (done ? "已回车" : "未找到输入框") << "\n"; }
        else if (command == QLatin1String("openmenu") && main) { bool done = false; for (QAction *top : main->menuBar()->actions()) { QString t = top->text(); t.remove(QLatin1Char(0x26)); if (top->menu() && t.startsWith(parts.value(1))) { main->menuBar()->setActiveAction(top); done = true; break; } } *out << (done ? "已打开" : "未找到菜单") << "\n"; }
        else if (command == QLatin1String("hovermenu")) { if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) { const QPoint p(parts.value(1).toInt(), parts.value(2).toInt()); QWidget *child = menu->childAt(p); QWidget *target = child ? child : menu; const QPoint local = target->mapFrom(menu, p); target->setAttribute(Qt::WA_UnderMouse, true); QEvent enter(QEvent::Enter); QApplication::sendEvent(target, &enter); QMouseEvent move(QEvent::MouseMove, local, target->mapToGlobal(local), Qt::NoButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(target, &move); target->update(); *out << "悬停 " << target->metaObject()->className() << "\n"; } }
        else if (command == QLatin1String("textfind")) { const QString needle = line.mid(9).trimmed(); for (QWidget *w : QApplication::allWidgets()) if (auto *browser = qobject_cast<QTextEdit *>(w)) { const QString html = browser->toHtml(); const int at = html.indexOf(needle); if (at < 0) continue; QWidget *view = w; while (view && !view->inherits("ServerView")) view = view->parentWidget(); *out << browser->metaObject()->className() << " \x27" << browser->objectName() << "\x27 view=" << (view ? view->property("scHandlerID").toString() : QString()) << " :: " << html.mid(qMax(0, at - 50), 400) << "\n"; } }
        else if (command == QLatin1String("scrollend")) { bool done = false; for (QWidget *top : QApplication::topLevelWidgets()) if (auto *area = top->findChild<QAbstractScrollArea *>(parts.value(1))) { area->verticalScrollBar()->setValue(area->verticalScrollBar()->maximum()); done = true; break; } *out << (done ? "已滚到底" : "未找到滚动区") << "\n"; }
        else if (command == QLatin1String("dumpmenubar") && main) dumpMenuBar(main);
        else if (command == QLatin1String("press")) press(parts.value(1));
        else if (command == QLatin1String("bmmiddle")) { bool done = false; if (QMenu *menu = nativeBookmarksMenu()) { std::function<QAction *(QMenu *)> find = [&](QMenu *m) -> QAction * { QMetaObject::invokeMethod(m, "aboutToShow", Qt::DirectConnection); for (QAction *a : m->actions()) { if (a->menu()) { if (QAction *x = find(a->menu())) return x; continue; } QString t = a->text(); t.remove(QLatin1Char(0x26)); if (!a->data().toString().isEmpty() && t.startsWith(parts.value(1))) return a; } return nullptr; }; if (QAction *a = find(menu)) { QMetaObject::invokeMethod(menu, "triggeredMiddle", Qt::QueuedConnection, Q_ARG(QAction *, a)); done = true; } } *out << (done ? "已发出中键" : "未找到书签") << "\n"; }
        else if (command == QLatin1String("wclick")) {
            // wclick <对象名> <提示文字前缀> <x> <y> <left|middle|right>：x/y 为负数时从右/下边量起
            QWidget *hit = nullptr;
            for (QWidget *w : QApplication::allWidgets()) if (w->isVisible() && w->objectName() == parts.value(1) && w->toolTip().startsWith(parts.value(2))) { hit = w; break; }
            if (!hit) *out << "未找到控件\n";
            else {
                int x = parts.value(3).toInt(), y = parts.value(4).toInt();
                if (x < 0) x += hit->width();
                if (y < 0) y += hit->height();
                const QPoint p(x, y);
                const QString b = parts.value(5);
                const Qt::MouseButton button = b == QLatin1String("right") ? Qt::RightButton : b == QLatin1String("middle") ? Qt::MiddleButton : Qt::LeftButton;
                QCursor::setPos(hit->mapToGlobal(p));
                QEnterEvent enter(p, hit->mapTo(hit->window(), p), hit->mapToGlobal(p)); QApplication::sendEvent(hit, &enter);
                hit->setAttribute(Qt::WA_UnderMouse, true);
                QMouseEvent move(QEvent::MouseMove, p, hit->mapToGlobal(p), Qt::NoButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(hit, &move);
                hit->repaint();
                if (b != QLatin1String("hover")) {
                    // 延后发送：右键菜单 exec() 会进入嵌套事件循环，不能卡住本条命令
                    const QPointer<QWidget> target(hit);
                    QTimer::singleShot(400, qApp, [target, p, button] {
                        if (!target) return;
                        QMouseEvent down(QEvent::MouseButtonPress, p, target->mapToGlobal(p), button, button, Qt::NoModifier); QApplication::sendEvent(target, &down);
                        if (!target) return;
                        QMouseEvent up(QEvent::MouseButtonRelease, p, target->mapToGlobal(p), button, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(target, &up);
                    });
                }
                *out << "已发送 " << b << " 到 " << hit->toolTip().section(QLatin1Char('\n'), 0, 0) << " 尺寸 " << hit->width() << "x" << hit->height() << "\n";
            }
        }
        else if (command == QLatin1String("meta")) { QObject *hit = nullptr; for (QWidget *w : QApplication::allWidgets()) if (w->inherits(parts.value(1).toLatin1().constData())) { hit = w; break; } if (hit) { const QMetaObject *m = hit->metaObject(); for (; m && m != &QObject::staticMetaObject; m = m->superClass()) { *out << "== " << m->className() << "\n"; for (int i = m->methodOffset(); i < m->methodCount(); ++i) *out << "  " << int(m->method(i).methodType()) << " " << m->method(i).methodSignature() << "\n"; if (QString::fromLatin1(m->className()).startsWith(QLatin1String("Q"))) break; } } else *out << "未找到\n"; }
        else if (command == QLatin1String("menupick")) { bool done = false; if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) for (QAction *a : menu->actions()) { QString t = a->text(); t.remove(QLatin1Char(0x26)); if (!a->isSeparator() && a->isVisible() && t.startsWith(parts.value(1))) { const QPoint p = menu->actionGeometry(a).center(); QMouseEvent move(QEvent::MouseMove, p, menu->mapToGlobal(p), Qt::NoButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(menu, &move); QMouseEvent down(QEvent::MouseButtonPress, p, menu->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(menu, &down); QMouseEvent up(QEvent::MouseButtonRelease, p, menu->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(menu, &up); done = true; break; } } *out << (done ? "已点击菜单项" : "未找到菜单项") << "\n"; }
        else if (command == QLatin1String("tops")) { for (QWidget *w : QApplication::topLevelWidgets()) if (QString::fromLatin1(w->metaObject()->className()).contains(parts.value(1))) *out << w->metaObject()->className() << " 0x" << QString::number(quintptr(w), 16) << " visible=" << w->isVisible() << " modal=" << w->isModal() << "\n"; }
        else if (command == QLatin1String("combo")) { bool done = false; for (QWidget *top : QApplication::topLevelWidgets()) if (auto *box = top->findChild<QComboBox *>(parts.value(1))) { const int i = parts.value(2).toInt(); box->setCurrentIndex(i); Q_EMIT box->activated(i); done = true; break; } *out << (done ? "已选择" : "未找到下拉框") << "\n"; }
        else if (command == QLatin1String("settext")) { const QString name = parts.value(1); const QString text = line.section(QLatin1Char(' '), 2); bool done = false; for (QWidget *top : QApplication::topLevelWidgets()) if (auto *edit = top->objectName() == name ? qobject_cast<QLineEdit *>(top) : top->findChild<QLineEdit *>(name)) { edit->setText(text); Q_EMIT edit->textEdited(text); done = true; break; } *out << (done ? "已设置 " : "未找到输入框 ") << name << "\n"; }
        else if (command == QLatin1String("clickin")) clickIn(parts.value(1), QPoint(parts.value(2).toInt(), parts.value(3).toInt()), parts.value(4) == QLatin1String("right"));
        else if (command == QLatin1String("grab")) grabNamed(parts.value(1), parts.value(2, parts.value(1)));
        else if (command == QLatin1String("close-dialogs")) { for (QWidget *w : QApplication::topLevelWidgets()) if (auto *d = qobject_cast<QDialog *>(w)) if (d->isVisible() && !d->inherits("com::teamspeak::ui::BookmarksManager")) { *out << "关闭 " << d->metaObject()->className() << "\n"; d->reject(); } }
        else if (command == QLatin1String("close-popups")) { while (QWidget *popup = QApplication::activePopupWidget()) popup->close(); }
        else *out << "未知命令或主窗口不存在\n";
    }

    // 以主窗口为底图，叠加其它可见顶层窗口（菜单、对话框）
    void shot(const QString &name) {
        QMainWindow *main = mainWindow();
        QWidget *base = main;
        if (!base) for (QWidget *w : QApplication::topLevelWidgets()) if (w->isVisible()) { base = w; break; }
        if (!base) { *out << "无可见窗口\n"; return; }
        QPixmap canvas = base->grab();
        QPainter painter(&canvas);
        const qreal ratio = canvas.devicePixelRatio();
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (w == base || !w->isVisible() || w->width() < 4 || w->height() < 4) continue;
            const QPoint offset = w->mapToGlobal(QPoint(0, 0)) - base->mapToGlobal(QPoint(0, 0));
            painter.drawPixmap(offset, w->grab());
            *out << "叠加 " << w->metaObject()->className() << " '" << w->windowTitle() << "' at " << offset.x() << "," << offset.y() << " " << w->width() << "x" << w->height() << "\n";
            // 对话框另外单独保存一张
            if (!qobject_cast<QMenu *>(w)) w->grab().save(dir + QStringLiteral("/%1-%2.png").arg(name, QString::fromLatin1(w->metaObject()->className()).replace(QLatin1String("::"), QLatin1String("_"))));
        }
        painter.end();
        Q_UNUSED(ratio);
        canvas.save(dir + QStringLiteral("/%1.png").arg(name));
        *out << "已保存 " << name << ".png\n";
    }

    // 找到点所在的窗口与子控件：优先弹出窗口
    QWidget *targetAt(QMainWindow *main, const QPoint &mainPoint, QPoint &local) {
        const QPoint global = main->mapToGlobal(mainPoint);
        QList<QWidget *> order;
        if (QWidget *popup = QApplication::activePopupWidget()) order << popup;
        for (QWidget *w : QApplication::topLevelWidgets()) if (w->isVisible() && w != main && !order.contains(w) && w->isModal()) order << w;
        order << main;
        for (QWidget *top : order) {
            const QPoint inside = top->mapFromGlobal(global);
            if (!top->rect().contains(inside)) continue;
            QWidget *child = top->childAt(inside);
            QWidget *target = child ? child : top;
            local = target->mapFromGlobal(global);
            return target;
        }
        return nullptr;
    }

    void click(QMainWindow *main, const QPoint &point, bool right) {
        QPoint local;
        QWidget *target = targetAt(main, point, local);
        if (!target) { *out << "该点没有控件\n"; return; }
        *out << "目标 " << target->metaObject()->className() << " '" << target->objectName() << "' local " << local.x() << "," << local.y() << "\n";
        const QPoint global = target->mapToGlobal(local);
        if (right) {
            QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::RightButton, Qt::RightButton, Qt::NoModifier);
            QApplication::sendEvent(target, &press);
            QContextMenuEvent menu(QContextMenuEvent::Mouse, local, global);
            QApplication::sendEvent(target, &menu);
            QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::RightButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(target, &release);
        } else {
            QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(target, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(target, &release);
        }
    }

    // 在指定顶层窗口（类名或对象名以此结尾）内的坐标处点击
    void clickIn(const QString &name, const QPoint &point, bool right) {
        for (QWidget *top : QApplication::topLevelWidgets()) {
            if (!top->isVisible() || !(QString::fromLatin1(top->metaObject()->className()).endsWith(name) || top->objectName() == name)) continue;
            QWidget *child = top->childAt(point);
            QWidget *target = child ? child : top;
            const QPoint local = target->mapFrom(top, point);
            *out << "目标 " << target->metaObject()->className() << " \x27" << target->objectName() << "\x27 \x27" << (qobject_cast<QAbstractButton *>(target) ? qobject_cast<QAbstractButton *>(target)->text() : QString()) << "\x27\n";
            const QPoint global = target->mapToGlobal(local);
            const Qt::MouseButton button = right ? Qt::RightButton : Qt::LeftButton;
            QMouseEvent press(QEvent::MouseButtonPress, local, global, button, button, Qt::NoModifier);
            QApplication::sendEvent(target, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, local, global, button, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(target, &release);
            return;
        }
        *out << "未找到窗口 " << name << "\n";
    }

    void hover(QMainWindow *main, const QPoint &point) {
        QPoint local;
        QWidget *target = targetAt(main, point, local);
        if (!target) return;
        // 向上找第一个开启了鼠标跟踪的按钮类控件
        target->setAttribute(Qt::WA_UnderMouse, true);
        QEvent enter(QEvent::Enter);
        QApplication::sendEvent(target, &enter);
        QMouseEvent move(QEvent::MouseMove, local, target->mapToGlobal(local), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(target, &move);
        target->update();
        *out << "悬停 " << target->metaObject()->className() << " '" << target->objectName() << "'\n";
    }

    void trigger(const QString &prefix) {
        QMainWindow *main = mainWindow();
        if (!main) return;
        QList<QAction *> candidates = main->findChildren<QAction *>();
        // 只展开菜单栏下的菜单（对其它窗口的右键菜单调用 aboutToShow 会让原客户端在无上下文时崩溃）
        std::function<void(QMenu *, int)> expand = [&](QMenu *menu, int depth) {
            if (!menu || depth > 6) return;
            QMetaObject::invokeMethod(menu, "aboutToShow", Qt::DirectConnection);
            for (QAction *action : menu->actions()) { candidates << action; if (action->menu()) expand(action->menu(), depth + 1); }
        };
        if (main->menuBar()) for (QAction *top : main->menuBar()->actions()) expand(top->menu(), 0);
        for (QAction *action : candidates) {
            QString text = action->text(); text.remove(QLatin1Char('&'));
            if (!prefix.isEmpty() && text.startsWith(prefix)) { *out << "触发 " << text << "\n"; QTimer::singleShot(0, action, &QAction::trigger); return; }
        }
        *out << "未找到动作 " << prefix << "\n";
    }

    void press(const QString &name) {
        for (QWidget *top : QApplication::topLevelWidgets()) {
            if (!top->isVisible()) continue;
            for (QAbstractButton *button : top->findChildren<QAbstractButton *>(name)) if (button->isVisible()) { *out << "点击 " << name << "\n"; QTimer::singleShot(0, button, &QAbstractButton::click); return; }
        }
        *out << "未找到按钮 " << name << "\n";
    }
    void grabNamed(const QString &name, const QString &file) {
        for (QWidget *top : QApplication::topLevelWidgets()) {
            if (!top->isVisible()) continue;
            QWidget *w = top->objectName() == name || QString::fromLatin1(top->metaObject()->className()).endsWith(name) ? top : top->findChild<QWidget *>(name);
            if (w && w->isVisible()) { w->grab().save(dir + QStringLiteral("/%1.png").arg(file)); *out << "已保存 " << file << ".png " << w->width() << "x" << w->height() << "\n"; return; }
        }
        *out << "未找到控件 " << name << "\n";
    }

    // 列出顶层窗口（类名或对象名以此结尾）内全部控件：类名、对象名、可见性、父对象
    void listWidgets(const QString &name) {
        for (QWidget *top : QApplication::topLevelWidgets()) {
            if (!top->isVisible() || !(QString::fromLatin1(top->metaObject()->className()).endsWith(name) || top->objectName() == name)) continue;
            for (QWidget *w : top->findChildren<QWidget *>()) *out << w->metaObject()->className() << " \x27" << w->objectName() << "\x27 visible=" << w->isVisible() << " parent=" << (w->parentWidget() ? w->parentWidget()->objectName() : QString()) << "\n";
            return;
        }
        *out << "未找到窗口 " << name << "\n";
    }
    // 测试用：把本地书签树的全部顶层项复制到“已同步”树，模拟同步书签
    void copyToRemote() {
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (!w->inherits("com::teamspeak::ui::BookmarksManager") || !w->isVisible()) continue;
            auto *local = w->findChild<QTreeView *>(QStringLiteral("localTreeView"));
            auto *remote = w->findChild<QTreeView *>(QStringLiteral("remoteTreeView"));
            if (!local || !remote || !local->model() || !remote->model()) break;
            QModelIndexList rows;
            for (int r = 0; r < local->model()->rowCount(); ++r) rows << local->model()->index(r, 0);
            QMimeData *data = local->model()->mimeData(rows);
            const bool ok = data && remote->model()->dropMimeData(data, Qt::CopyAction, remote->model()->rowCount(), 0, QModelIndex());
            delete data;
            *out << "复制 " << rows.size() << " 项 结果=" << ok << " 远程行数=" << remote->model()->rowCount() << "\n";
            return;
        }
        *out << "书签窗口未打开\n";
    }
    // 导出菜单栏某个菜单（文字前缀）的全部动作，含子菜单
    void dumpMenu(const QString &prefix) {
        QMainWindow *main = mainWindow();
        if (!main) return;
        std::function<void(QMenu *, int)> walk = [&](QMenu *menu, int depth) {
            QMetaObject::invokeMethod(menu, "aboutToShow", Qt::DirectConnection);
            for (QAction *a : menu->actions()) {
                *out << QString(depth * 2, QLatin1Char(' ')) << (a->isSeparator() ? QStringLiteral("----") : a->text()) << " | name=" << a->objectName() << " data=" << a->data().toString() << " type=" << a->data().typeName() << " tip=" << a->toolTip() << " status=" << a->statusTip() << " icon=" << !a->icon().isNull() << " enabled=" << a->isEnabled() << " visible=" << a->isVisible() << " shortcut=" << a->shortcut().toString() << "\n";
                if (a->menu()) walk(a->menu(), depth + 1);
            }
        };
        for (QAction *top : main->menuBar()->actions()) { QString t = top->text(); t.remove(QLatin1Char('&')); if (top->menu() && t.startsWith(prefix)) { *out << "menu " << top->menu()->objectName() << " class=" << top->menu()->metaObject()->className() << "\n"; walk(top->menu(), 0); return; } }
        *out << "未找到菜单\n";
    }
    // 导出服务器标签页：标题、提示、各页面对象的属性
    // 在 qApp 与全部顶层窗口的对象树中查找类名包含关键字的对象
    void findObjects(const QString &key) {
        QList<QObject *> roots; roots << qApp; for (QWidget *w : QApplication::topLevelWidgets()) roots << w;
        QSet<QObject *> seen;
        for (QObject *root : roots) for (QObject *o : root->findChildren<QObject *>()) {
            if (seen.contains(o)) continue; seen.insert(o);
            const QString cls = QString::fromLatin1(o->metaObject()->className());
            if (cls.contains(key, Qt::CaseInsensitive)) *out << cls << " \x27" << o->objectName() << "\x27 parent=" << (o->parent() ? o->parent()->metaObject()->className() : "") << "\n";
        }
        // 也检查 qApp 直接子对象的类名
        for (QObject *o : qApp->children()) *out << "app-child " << o->metaObject()->className() << " \x27" << o->objectName() << "\x27\n";
    }
    // 只读查询当前客户端的 settings.db（测试用）
    void runSql(const QString &query) {
        const QString path = QDir(QString::fromLocal8Bit(qgetenv("TS3_CONFIG_DIR"))).filePath(QStringLiteral("settings.db"));
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("maclightProbeSql"));
            db.setDatabaseName(path);
            db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
            if (!db.open()) { *out << "打开失败 " << db.lastError().text() << "\n"; }
            else {
                QSqlQuery q(db);
                if (!q.exec(query)) *out << "查询失败 " << q.lastError().text() << "\n";
                int rows = 0;
                while (q.next() && rows < 80) { QStringList cols; for (int i = 0; i < q.record().count(); ++i) cols << q.value(i).toString().left(8000); *out << cols.join(QStringLiteral(" | ")) << "\n"; ++rows; }
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(QStringLiteral("maclightProbeSql"));
    }
    void dumpTabs() {
        QMainWindow *main = mainWindow();
        if (!main) return;
        for (QTabWidget *tabs : main->findChildren<QTabWidget *>()) {
            if (!tabs->inherits("ServerViewManager")) continue;
            for (int i = 0; i < tabs->count(); ++i) {
                QWidget *page = tabs->widget(i);
                *out << "[" << i << "] text=" << tabs->tabText(i) << " tip=" << tabs->tabToolTip(i) << " class=" << page->metaObject()->className() << "\n";
                const QMetaObject *mo = page->metaObject();
                for (int p = 0; p < mo->propertyCount(); ++p) { const QMetaProperty prop = mo->property(p); if (p >= QWidget::staticMetaObject.propertyCount()) *out << "   prop " << prop.name() << " = " << prop.read(page).toString() << "\n"; }
                for (const QByteArray &name : page->dynamicPropertyNames()) *out << "   dyn " << name << " = " << page->property(name).toString() << "\n";
                for (int m = mo->methodOffset(); m < mo->methodCount(); ++m) *out << "   method " << mo->method(m).methodSignature() << "\n";
            }
        }
    }
    void dumpBookmarks(const QString &treeName) {
        QWidget *manager = nullptr;
        for (QWidget *w : QApplication::topLevelWidgets()) if (w->inherits("com::teamspeak::ui::BookmarksManager") && w->isVisible()) manager = w;
        if (!manager) { *out << "书签窗口未打开\n"; return; }
        auto *tree = manager->findChild<QTreeView *>(treeName);
        if (!tree) { *out << "未找到树 " << treeName << "\n"; return; }
        *out << "model " << (tree->model() ? tree->model()->metaObject()->className() : "null") << "\n";
        if (!tree || !tree->model()) return;
        QAbstractItemModel *model = tree->model();
        std::function<void(const QModelIndex &, int)> walk = [&](const QModelIndex &parent, int depth) {
            for (int row = 0; row < model->rowCount(parent); ++row) {
                const QModelIndex index = model->index(row, 0, parent);
                *out << QString(depth * 2, QLatin1Char(' ')) << "[" << row << "] children=" << model->rowCount(index) << " hidden=" << tree->isRowHidden(row, parent) << "\n";
                const QMap<int, QVariant> roles = model->itemData(index);
                for (int role = 0; role < Qt::UserRole + 40; ++role) {
                    const QVariant value = model->data(index, role);
                    if (value.isValid() && (role == 0 || role >= Qt::UserRole)) *out << QString(depth * 2 + 4, QLatin1Char(' ')) << role << " = " << value.toString().left(120) << "\n";
                }
                walk(index, depth + 1);
            }
        };
        walk(QModelIndex(), 0);
        const QModelIndex current = tree->currentIndex();
        *out << "current row " << current.row() << " valid=" << current.isValid() << "\n";
    }

    void dumpMenuBar(QMainWindow *main) {
        QMenuBar *bar = main->menuBar();
        *out << "menubar visible=" << bar->isVisible() << " " << bar->width() << "x" << bar->height() << " tidied=" << bar->property("maclightMenuBarTidied").toBool() << "\n";
        for (QWidget *layer : bar->findChildren<QWidget *>(QStringLiteral("MacLightMenuBarIcons")))
            *out << "layer visible=" << layer->isVisible() << " geo=" << layer->x() << "," << layer->y() << " " << layer->width() << "x" << layer->height() << "\n";
        for (QAction *a : bar->actions()) { const QRect g = bar->actionGeometry(a); *out << "action '" << a->text() << "' " << g.x() << "," << g.y() << " " << g.width() << "x" << g.height() << "\n"; }
    }
};

} // namespace

void installDevProbe() {
    const QString directory = QString::fromLocal8Bit(qgetenv("MACLIGHT_PROBE_DIR"));
    if (directory.isEmpty() || !qApp || qApp->findChild<QObject *>(QStringLiteral("maclightDevProbe"), Qt::FindDirectChildrenOnly)) return;
    new DevProbe(directory);
}
