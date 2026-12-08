// 3.7.7 书签数据与连接记录（见 BookmarkData.h 说明）
#include "BookmarkData.h"
#include "BackgroundAppearance.h"
#include "NativeAvatar.h"
#include "ThemeEngine.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtGui/QIcon>
#include <QtSvg/QSvgRenderer>
#include <QtGui/QPainter>
#include <QtSql/QSqlDatabase>
#include <QtSql/QSqlQuery>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QAction>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTreeView>

#include <functional>

namespace {

QString plain(QString text) {
    text.remove(QLatin1Char('&'));
    const int bracket = text.indexOf(QLatin1Char('('));
    return bracket > 0 ? text.left(bracket).trimmed() : text.trimmed();
}

QMainWindow *mainWindow() {
    for (QWidget *w : QApplication::topLevelWidgets()) if (w->inherits("MainWindow")) if (auto *main = qobject_cast<QMainWindow *>(w)) return main;
    return nullptr;
}

QTabWidget *serverTabs() {
    QMainWindow *main = mainWindow();
    if (!main) return nullptr;
    for (QTabWidget *tabs : main->findChildren<QTabWidget *>()) if (tabs->inherits("ServerViewManager")) return tabs;
    return nullptr;
}

// ---------- 只读查询 settings.db 中的书签地址 ----------
// 书签以 protobuf 存于 ProtobufItems 表：外层 2=唯一标识、6=类型（0 书签 / 6 文件夹）；书签内容在 16：1=名称、2=地址、3=端口。
// 只解析书签类型，身份等其他类型的数据一律跳过、不读取内容。
struct PbReader {
    const QByteArray &data;
    int pos = 0;
    int end = 0;
    bool varint(quint64 &value) {
        value = 0;
        for (int shift = 0; shift < 64 && pos < end; shift += 7) {
            const quint8 byte = quint8(data[pos++]);
            value |= quint64(byte & 0x7f) << shift;
            if (!(byte & 0x80)) return true;
        }
        return false;
    }
    // 读下一个字段；长度型字段返回其区间
    bool next(int &field, int &wire, quint64 &number, int &from, int &length) {
        if (pos >= end) return false;
        quint64 key = 0;
        if (!varint(key)) return false;
        field = int(key >> 3); wire = int(key & 7);
        if (wire == 0) return varint(number);
        if (wire == 2) { quint64 len = 0; if (!varint(len) || pos + qint64(len) > end) return false; from = pos; length = int(len); pos += int(len); return true; }
        if (wire == 5) { pos += 4; return pos <= end; }
        if (wire == 1) { pos += 8; return pos <= end; }
        return false;
    }
};

QString configRoot() {
    const QString cache = nativeAvatarCacheRoot();
    if (!cache.isEmpty()) return QFileInfo(cache).absolutePath();
    const QString custom = qEnvironmentVariable("TS3_CONFIG_DIR");
    if (!custom.isEmpty()) return custom;
    const QString roaming = qEnvironmentVariable("APPDATA");
    return roaming.isEmpty() ? QString() : QDir(roaming).filePath(QStringLiteral("TS3Client"));
}

struct AddressCache {
    QHash<QString, QString> addresses;
    QDateTime stamp;
    QElapsedTimer checked;
};
AddressCache &addressCache() { static AddressCache cache; return cache; }

void reloadAddresses() {
    AddressCache &cache = addressCache();
    if (cache.checked.isValid() && cache.checked.elapsed() < 1500) return;
    cache.checked.start();
    const QString path = QDir(configRoot()).filePath(QStringLiteral("settings.db"));
    const QFileInfo info(path);
    if (!info.exists() || info.lastModified() == cache.stamp) return;
    QHash<QString, QString> found;
    const QString connection = QStringLiteral("maclightBookmarkRead");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(path);
        db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=200"));
        if (db.open()) {
            QSqlQuery query(db);
            if (query.exec(QStringLiteral("SELECT value FROM ProtobufItems"))) {
                while (query.next()) {
                    const QByteArray value = query.value(0).toByteArray();
                    PbReader outer{value, 0, value.size()};
                    int field = 0, wire = 0, from = 0, length = 0; quint64 number = 0;
                    QString id; quint64 type = 99; int bodyFrom = -1, bodyLength = 0;
                    while (outer.next(field, wire, number, from, length)) {
                        if (field == 2 && wire == 2) id = QString::fromUtf8(value.mid(from, length));
                        else if (field == 6 && wire == 0) type = number;
                        else if (field == 16 && wire == 2) { bodyFrom = from; bodyLength = length; }
                    }
                    if (type != 0 || id.isEmpty() || bodyFrom < 0) continue;
                    PbReader body{value, bodyFrom, bodyFrom + bodyLength};
                    QString address; quint64 port = 0;
                    while (body.next(field, wire, number, from, length)) {
                        if (field == 2 && wire == 2) address = QString::fromUtf8(value.mid(from, length)).trimmed();
                        else if (field == 3 && wire == 0) port = number;
                    }
                    if (address.isEmpty()) continue;
                    if (port && port != 9987 && !address.contains(QLatin1Char(':'))) address += QStringLiteral(":%1").arg(port);
                    found.insert(id, address);
                }
            }
            db.close();
            cache.addresses = found;
            cache.stamp = info.lastModified();
        }
    }
    QSqlDatabase::removeDatabase(connection);
}

// 原“连接”窗口最后使用的服务器（原客户端写入 Connecting 表）
QString lastUsedServer() {
    const QString path = QDir(configRoot()).filePath(QStringLiteral("settings.db"));
    if (!QFileInfo::exists(path)) return {};
    QString result;
    const QString connection = QStringLiteral("maclightLastServerRead");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(path);
        db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=200"));
        if (db.open()) {
            QSqlQuery query(db);
            if (query.exec(QStringLiteral("SELECT value FROM Connecting WHERE key='LastUsedServer'")) && query.next()) result = query.value(0).toString().trimmed();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connection);
    return result;
}

// ---------- 书签连接记录 ----------
struct LaunchState {
    QString pendingId;
    QElapsedTimer pendingAge;
    QString knownLastServer;
    bool lastServerRead = false;
};
LaunchState &launchState() { static LaunchState state; return state; }

QString recentPath() {
    const QString root = backgroundSettingsDirectory();
    return root.isEmpty() ? QString() : QDir(root).filePath(QStringLiteral("recent-servers.json"));
}

QVector<RecentServer> loadRecent() {
    QVector<RecentServer> list;
    QFile file(recentPath());
    if (recentPath().isEmpty() || !file.open(QIODevice::ReadOnly)) return list;
    for (const QJsonValue &value : QJsonDocument::fromJson(file.readAll()).array()) {
        const QJsonObject object = value.toObject();
        RecentServer server{object.value(QStringLiteral("name")).toString(), object.value(QStringLiteral("address")).toString(), object.value(QStringLiteral("bookmark")).toString()};
        if (!server.name.isEmpty() && (!server.address.isEmpty() || !server.bookmarkId.isEmpty())) list << server;
    }
    return list;
}

void saveRecent(const QVector<RecentServer> &list) {
    if (recentPath().isEmpty()) return;
    QDir().mkpath(QFileInfo(recentPath()).absolutePath());
    QJsonArray array;
    for (const RecentServer &server : list) array.append(QJsonObject{{QStringLiteral("name"), server.name}, {QStringLiteral("address"), server.address}, {QStringLiteral("bookmark"), server.bookmarkId}});
    QSaveFile file(recentPath());
    if (!file.open(QIODevice::WriteOnly)) return;
    file.write(QJsonDocument(array).toJson(QJsonDocument::Compact));
    file.commit();
}

void addRecent(const RecentServer &server) {
    if (server.name.isEmpty() || (server.address.isEmpty() && server.bookmarkId.isEmpty())) return;
    QVector<RecentServer> list = loadRecent();
    for (int i = list.size() - 1; i >= 0; --i) {
        const RecentServer &old = list[i];
        if ((!server.bookmarkId.isEmpty() && old.bookmarkId == server.bookmarkId) || (!server.address.isEmpty() && old.address.compare(server.address, Qt::CaseInsensitive) == 0)) list.remove(i);
    }
    list.prepend(server);
    while (list.size() > 8) list.removeLast();
    saveRecent(list);
}

void collectMenu(QMenu *menu, QVector<BookmarkNode> &into, int depth) {
    if (!menu || depth > 8) return;
    if (!menu->isVisible()) QMetaObject::invokeMethod(menu, "aboutToShow", Qt::DirectConnection);
    for (QAction *action : menu->actions()) {
        if (action->isSeparator() || action->property("maclightRichRow").toBool()) continue;
        if (action->menu()) {
            BookmarkNode folder;
            folder.folder = true;
            folder.name = plain(action->text());
            collectMenu(action->menu(), folder.children, depth + 1);
            into << folder;
            continue;
        }
        const QString id = action->data().toString();
        if (id.isEmpty()) continue;   // 添加到书签、管理书签等
        BookmarkNode node;
        node.id = id;
        node.name = plain(action->text());
        node.address = bookmarkAddress(id);
        into << node;
    }
}

// 查找书签动作；owner 返回直接包含它的原书签菜单（文件夹子菜单同为 BookmarksMenu）
QAction *findBookmarkAction(QMenu *menu, const QString &id, int depth = 0, QMenu **owner = nullptr) {
    if (!menu || depth > 8) return nullptr;
    if (!menu->isVisible()) QMetaObject::invokeMethod(menu, "aboutToShow", Qt::DirectConnection);
    for (QAction *action : menu->actions()) {
        if (action->menu()) { if (QAction *inner = findBookmarkAction(action->menu(), id, depth + 1, owner)) return inner; continue; }
        if (!action->isSeparator() && action->data().toString() == id) { if (owner) *owner = menu; return action; }
    }
    return nullptr;
}

bool viewConnected(QWidget *view) {
    auto *tree = view ? view->findChild<QTreeView *>(QStringLiteral("ServerTreeView")) : nullptr;
    return tree && tree->model() && tree->model()->rowCount() > 0;
}

// 原“连接”窗口在显示前设为不上屏，填入地址后按原按钮连接
class SilentConnect final : public QObject {
public:
    explicit SilentConnect(const QString &address, bool newTab) : QObject(qApp), address(address), newTab(newTab) {
        qApp->installEventFilter(this);
        QTimer::singleShot(5000, this, [this] { deleteLater(); });
    }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (done || !watched->isWidgetType() || watched->objectName() != QLatin1String("connectDialog")) return false;
        auto *dialog = static_cast<QWidget *>(watched);
        if (event->type() == QEvent::Polish || event->type() == QEvent::Show) dialog->setAttribute(Qt::WA_DontShowOnScreen, true);
        if (event->type() == QEvent::Show) {
            done = true;
            const QPointer<QWidget> guarded(dialog);
            QTimer::singleShot(0, this, [this, guarded] {
                if (guarded) {
                    if (auto *edit = guarded->findChild<QLineEdit *>(QStringLiteral("ipLineEdit"))) edit->setText(address);
                    auto *button = guarded->findChild<QPushButton *>(newTab ? QStringLiteral("connectNewTabButton") : QStringLiteral("connectButton"));
                    if (button && button->isEnabled()) button->click();
                    else if (auto *box = qobject_cast<QDialog *>(guarded.data())) box->reject();
                }
                deleteLater();
            });
        }
        return false;
    }
private:
    QString address;
    bool newTab = false;
    bool done = false;
};

} // namespace

QMenu *nativeBookmarksMenu() {
    QMainWindow *main = mainWindow();
    if (!main || !main->menuBar()) return nullptr;
    for (QAction *top : main->menuBar()->actions())
        if (top->menu() && top->menu()->inherits("com::teamspeak::ui::BookmarksMenu")) return top->menu();
    for (QAction *top : main->menuBar()->actions())
        if (top->menu() && plain(top->text()).startsWith(QStringLiteral("书签"))) return top->menu();
    return nullptr;
}

QVector<BookmarkNode> currentBookmarks() {
    QVector<BookmarkNode> list;
    reloadAddresses();
    collectMenu(nativeBookmarksMenu(), list, 0);
    return list;
}

QString bookmarkAddress(const QString &id) {
    reloadAddresses();
    return addressCache().addresses.value(id);
}

bool connectBookmark(const QString &id, bool newTab) {
    QTabWidget *tabs = serverTabs();
    const bool currentBusy = tabs && viewConnected(tabs->currentWidget());
    QMenu *owner = nullptr;
    if (QAction *action = findBookmarkAction(nativeBookmarksMenu(), id, 0, &owner)) {
        if (newTab && currentBusy && owner) {
            // 原菜单中键 = 在新标签页中连接；本信号不经过 QMenu::triggered，需自行记录书签
            launchState().pendingId = id;
            launchState().pendingAge.start();
            QMetaObject::invokeMethod(owner, "triggeredMiddle", Qt::DirectConnection, Q_ARG(QAction *, action));
        } else {
            action->trigger();
        }
        return true;
    }
    const QString address = bookmarkAddress(id);
    if (address.isEmpty()) return false;
    launchState().pendingId = id;
    launchState().pendingAge.start();
    connectAddress(address, newTab);
    return true;
}

bool switchToBookmark(const QString &id) {
    QTabWidget *tabs = serverTabs();
    if (!tabs || id.isEmpty()) return false;
    for (int i = 0; i < tabs->count(); ++i) {
        QWidget *view = tabs->widget(i);
        if (view->property("maclightRailState").toString() != QLatin1String("connected")) continue;
        if (bookmarkForView(view, tabs->tabText(i)) != id) continue;
        tabs->setCurrentIndex(i);
        return true;
    }
    return false;
}

void openBookmark(const QString &id) {
    if (!switchToBookmark(id)) connectBookmark(id, false);
}

std::function<bool(const QString &)> &editorOpener() { static std::function<bool(const QString &)> opener; return opener; }

void setBookmarkEditorOpener(std::function<bool(const QString &)> opener) { editorOpener() = std::move(opener); }

void editBookmarkById(const QString &id) {
    QMenu *owner = nullptr;
    QAction *action = findBookmarkAction(nativeBookmarksMenu(), id, 0, &owner);
    if (action && owner) {
        QMetaObject::invokeMethod(owner, "editBookmark", Qt::DirectConnection, Q_ARG(QAction *, action));
    } else if (QMenu *menu = nativeBookmarksMenu()) {
        // 找不到原菜单项时退回为打开书签管理
        for (QAction *item : menu->actions())
            if (!item->menu() && !item->isSeparator() && item->data().toString().isEmpty() && plain(item->text()).startsWith(QStringLiteral("管理书签"))) { item->trigger(); break; }
    }
    // 书签窗口显示后展开该书签的编辑面板（窗口可能稍后才显示，失败时再试一次）
    QTimer::singleShot(0, qApp, [id] {
        if (editorOpener() && !editorOpener()(id)) QTimer::singleShot(250, qApp, [id] { if (editorOpener()) editorOpener()(id); });
    });
}

void execBookmarkMenu(const QString &id, const QPoint &globalPos, const std::function<void()> &beforeRun) {
    if (id.isEmpty()) return;
    QMenu menu;
    menu.setObjectName(QStringLiteral("MacLightBookmarkContextMenu"));
    const qreal ratio = qApp->devicePixelRatio();
    const QColor ink = themeColors().text2;
    const auto icon = [ratio, ink](const char *paths) {
        const QString svg = QStringLiteral("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='%1' stroke-width='1.8' stroke-linecap='round' stroke-linejoin='round'>%2</svg>").arg(ink.name(), QLatin1String(paths));
        QSvgRenderer renderer(svg.toUtf8());
        QPixmap pixmap(QSize(15, 15) * ratio);
        pixmap.setDevicePixelRatio(ratio);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        renderer.render(&painter, QRectF(0, 0, 15, 15));
        return QIcon(pixmap);
    };
    const bool connected = bookmarkState(id) == 1;
    QAction *open = menu.addAction(icon("<path d='M9 3v5M15 3v5M6.5 8h11v3a5.5 5.5 0 0 1-11 0zM12 16.5v4'/>"), connected ? QStringLiteral("切换到此服务器") : QStringLiteral("连接"));
    QAction *newTab = menu.addAction(icon("<rect x='3' y='6' width='13' height='13' rx='2.5'/><path d='M8 3h10a3 3 0 0 1 3 3v10M9.5 10v5M7 12.5h5'/>"), QStringLiteral("在新标签页中连接"));
    menu.addSeparator();
    QAction *edit = menu.addAction(icon("<path d='M4 20h4L19 9l-4-4L4 16zM13.5 6.5l4 4'/>"), QStringLiteral("编辑书签…"));
    QAction *copy = menu.addAction(icon("<path d='M10 14a4 4 0 0 0 5.7 0l3-3a4 4 0 0 0-5.7-5.7l-1 1M14 10a4 4 0 0 0-5.7 0l-3 3a4 4 0 0 0 5.7 5.7l1-1'/>"), QStringLiteral("复制地址"));
    const QString address = bookmarkAddress(id);
    copy->setEnabled(!address.isEmpty());
    QAction *chosen = menu.exec(globalPos);
    if (!chosen) return;
    if (beforeRun) beforeRun();
    if (chosen == open) QTimer::singleShot(0, qApp, [id] { openBookmark(id); });
    else if (chosen == newTab) QTimer::singleShot(0, qApp, [id] { connectBookmark(id, true); });
    else if (chosen == edit) QTimer::singleShot(0, qApp, [id] { editBookmarkById(id); });
    else if (chosen == copy) QApplication::clipboard()->setText(address);
}

void connectAddress(const QString &address, bool newTabWanted) {
    QMainWindow *main = mainWindow();
    if (!main || address.trimmed().isEmpty()) return;
    QAction *connect = nullptr;
    for (QAction *top : main->menuBar()->actions()) {
        if (!top->menu() || plain(top->text()) != QStringLiteral("连接")) continue;
        for (QAction *action : top->menu()->actions()) if (!action->menu() && plain(action->text()) == QStringLiteral("连接")) connect = action;
    }
    if (!connect) return;
    QTabWidget *tabs = serverTabs();
    const bool newTab = newTabWanted && tabs && viewConnected(tabs->currentWidget());
    new SilentConnect(address.trimmed(), newTab);
    QTimer::singleShot(0, connect, &QAction::trigger);
}

int bookmarkState(const QString &id) {
    QTabWidget *tabs = serverTabs();
    if (!tabs || id.isEmpty()) return 0;
    int state = 0;
    for (int i = 0; i < tabs->count(); ++i) {
        QWidget *view = tabs->widget(i);
        if (bookmarkForView(view, QString()) != id) continue;
        const QString rail = view->property("maclightRailState").toString();
        if (rail == QLatin1String("connected")) return 1;
        if (rail == QLatin1String("lost")) state = 2;
    }
    return state;
}

QString bookmarkForView(QWidget *view, const QString &title) {
    if (!view) return {};
    const QString recorded = view->property("maclightBookmarkId").toString();
    if (!recorded.isEmpty() || title.isEmpty()) return recorded;
    // 未经书签连接：服务器名与某个书签名称相同即视为已在书签中
    std::function<QString(const QVector<BookmarkNode> &)> match = [&](const QVector<BookmarkNode> &list) -> QString {
        for (const BookmarkNode &node : list) {
            if (node.folder) { const QString inner = match(node.children); if (!inner.isEmpty()) return inner; }
            else if (node.name.compare(title, Qt::CaseInsensitive) == 0) return node.id;
        }
        return QString();
    };
    return match(currentBookmarks());
}

void noteViewConnected(QWidget *view, const QString &title) {
    if (!view) return;
    LaunchState &state = launchState();
    if (!state.lastServerRead) { state.knownLastServer = lastUsedServer(); state.lastServerRead = true; }
    RecentServer recent;
    recent.name = title;
    if (!state.pendingId.isEmpty() && state.pendingAge.isValid() && state.pendingAge.elapsed() < 20000) {
        view->setProperty("maclightBookmarkId", state.pendingId);
        recent.bookmarkId = state.pendingId;
        recent.address = bookmarkAddress(state.pendingId);
        state.pendingId.clear();
    } else {
        // 经原“连接”窗口连接：原客户端会更新“最后使用的服务器”
        const QString last = lastUsedServer();
        if (!last.isEmpty() && last != state.knownLastServer) {
            recent.address = last;
            // 同一标签改连了别的地址：之前记录的书签不再对应这个服务器
            view->setProperty("maclightBookmarkId", QVariant());
        }
        state.knownLastServer = last;
        if (!view->property("maclightBookmarkId").toString().isEmpty()) recent.bookmarkId = view->property("maclightBookmarkId").toString();
    }
    addRecent(recent);
}

QVector<RecentServer> recentServers(int limit) {
    QVector<RecentServer> list = loadRecent();
    if (list.size() > limit) list.resize(limit);
    return list;
}

void connectRecent(const RecentServer &server, bool newTab) {
    if (!server.bookmarkId.isEmpty()) {
        if (!newTab && switchToBookmark(server.bookmarkId)) return;
        if (connectBookmark(server.bookmarkId, newTab)) return;
    }
    if (!server.address.isEmpty()) connectAddress(server.address, newTab);
}

QString bookmarkAbbreviation(const QString &title) {
    QStringList words; QString word;
    for (const QChar ch : title) {
        if (ch.isLetterOrNumber()) {
            if (ch.script() == QChar::Script_Han) { if (!word.isEmpty()) { words << word; word.clear(); } words << QString(ch); }
            else word += ch;
        } else if (!word.isEmpty()) { words << word; word.clear(); }
    }
    if (!word.isEmpty()) words << word;
    if (words.isEmpty()) return QStringLiteral("?");
    if (words.first().size() == 1 && words.first().at(0).script() == QChar::Script_Han)
        return words.size() > 1 && words.at(1).at(0).script() == QChar::Script_Han ? words.at(0) + words.at(1) : words.at(0);
    if (words.size() > 1) return QString(words.at(0).at(0)).toUpper() + QString(words.at(1).at(0)).toUpper();
    return QString(words.at(0).at(0)).toUpper() + words.at(0).mid(1, 1);
}

QPixmap bookmarkBadge(const QString &title, int side, qreal ratio, QFont font) {
    QPixmap pixmap(QSize(side, side) * ratio);
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(avatarColorFor(title));
    painter.drawRoundedRect(QRectF(0, 0, side, side), side * 0.28, side * 0.28);
    const QString text = bookmarkAbbreviation(title);
    font.setBold(true);
    font.setPixelSize(qMax(7, int(text.size() > 1 ? side * 0.32 : side * 0.42)));
    painter.setFont(font);
    painter.setPen(Qt::white);
    painter.drawText(QRectF(0, 0, side, side), Qt::AlignCenter, text);
    return pixmap;
}

void installBookmarkTracking(QMenu *menu) {
    if (!menu || menu->property("maclightBookmarkTracked").toBool()) return;
    menu->setProperty("maclightBookmarkTracked", true);
    QObject::connect(menu, &QMenu::triggered, menu, [](QAction *action) {
        const QString id = action ? action->data().toString() : QString();
        if (id.isEmpty() || action->menu()) return;
        launchState().pendingId = id;
        launchState().pendingAge.start();
    });
}
