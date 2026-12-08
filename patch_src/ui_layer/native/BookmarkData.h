#pragma once

// 3.7.7 书签数据与连接记录：供书签下拉菜单（富菜单）、竖栏书签面板与服务器右键菜单共用。
// 书签列表、文件夹与顺序以原“书签”菜单为准（含已同步书签）；地址只读地从客户端 settings.db 查询，
// 连接始终触发原客户端自己的书签动作或原“连接”窗口，不自行建立连接、不写入任何客户端数据。

#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtGui/QFont>
#include <QtGui/QPixmap>
#include <QtCore/QPoint>

#include <functional>

class QAction;
class QMenu;
class QWidget;

struct BookmarkNode {
    QString id;            // 书签唯一标识（文件夹为空）
    QString name;
    QString address;       // 地址（端口不是 9987 时附带 :端口）；查不到时为空
    bool folder = false;
    QVector<BookmarkNode> children;
};

// 原“书签”菜单（触发 aboutToShow 让原客户端生成菜单项）
QMenu *nativeBookmarksMenu();
// 当前全部书签（树形）
QVector<BookmarkNode> currentBookmarks();
// 书签地址（按唯一标识，带缓存；数据库更新后自动重读）
QString bookmarkAddress(const QString &id);
// 触发原书签菜单中的连接动作；找不到时按地址用原“连接”窗口连接。
// newTab 为真时走原菜单的中键信号 triggeredMiddle（原客户端在新标签页中连接，保留书签里的昵称、密码等设置）；
// 当前标签还没连接任何服务器时直接用当前标签，不留下空标签。
bool connectBookmark(const QString &id, bool newTab = false);
// 3.7.8 左键单击书签：已连接则切到它的标签页，否则在当前标签页连接
void openBookmark(const QString &id);
// 书签已连接时切到对应标签页，返回是否切换
bool switchToBookmark(const QString &id);
// 打开原书签管理并定位到该书签（原菜单信号 editBookmark），随后由书签窗口外观展开编辑面板
void editBookmarkById(const QString &id);
// 书签窗口外观注册：在已打开的书签窗口中展开指定书签的编辑面板，成功返回 true
void setBookmarkEditorOpener(std::function<bool(const QString &)> opener);
// 书签右键菜单：连接 / 在新标签页中连接 / 编辑书签… / 复制地址。beforeRun 在执行所选项前调用（用于关闭弹出层）
void execBookmarkMenu(const QString &id, const QPoint &globalPos, const std::function<void()> &beforeRun);
// 用原“连接”窗口（不显示）连接一个地址。newTab 为真且当前标签已连接时在新标签页打开，否则在当前标签页连接
void connectAddress(const QString &address, bool newTab = true);

// 书签连接状态：0 未连接，1 已连接，2 连接已丢失（依据竖栏写在服务器视图上的状态）
int bookmarkState(const QString &id);
// 服务器视图对应的书签（经书签连接时记录）；没有时按服务器名与书签名匹配
QString bookmarkForView(QWidget *view, const QString &title);
// 竖栏在服务器视图首次连上时调用：认领刚触发的书签连接，并记入“最近连接”
void noteViewConnected(QWidget *view, const QString &title);

struct RecentServer {
    QString name;
    QString address;
    QString bookmarkId;
};
QVector<RecentServer> recentServers(int limit = 3);
void connectRecent(const RecentServer &server, bool newTab = false);

// 书签字母头像（与书签管理卡片一致）
QString bookmarkAbbreviation(const QString &title);
QPixmap bookmarkBadge(const QString &title, int side, qreal ratio, QFont font);

// 记录书签菜单动作被触发（原菜单、富菜单行、书签面板卡片都会经过原动作）
void installBookmarkTracking(QMenu *menu);
