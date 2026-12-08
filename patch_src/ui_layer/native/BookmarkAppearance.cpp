#include "BookmarkAppearance.h"
#include "ThemeEngine.h"
#include "BookmarkData.h"

#include <QtCore/QEvent>
#include <QtCore/QPointer>
#include <QtGui/QScreen>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtGui/QPainter>
#include <QtSvg/QSvgRenderer>
#include <QtCore/QItemSelectionModel>
#include <QtCore/QSignalBlocker>
#include <QtGui/QResizeEvent>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QAction>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QApplication>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QShortcut>
#include <QtWidgets/QTreeView>
#include <QtWidgets/QWidgetAction>
#include <QtGui/QMouseEvent>

#include <functional>

namespace {

// ---------- 3.7.6 顶部菜单栏（方案 A）：保留菜单栏，菜单名前加图标，去掉 (C)(B) 助记字母 ----------
QString menuIconPath(const QString &title) {
    if (title == QStringLiteral("连接")) return QStringLiteral("<path d='M9 3v5M15 3v5M6.5 8h11v3a5.5 5.5 0 0 1-11 0zM12 16.5v4'/>");
    if (title == QStringLiteral("书签")) return QStringLiteral("<path d='M6.5 3.5h11v17L12 16.5l-5.5 4z'/>");
    if (title == QStringLiteral("自己")) return QStringLiteral("<circle cx='12' cy='8.5' r='3.8'/><path d='M4.5 20a7.5 7.5 0 0 1 15 0'/>");
    if (title == QStringLiteral("权限")) return QStringLiteral("<path d='M12 3.5l7 3v5c0 4.5-3 7.8-7 9-4-1.2-7-4.5-7-9v-5z'/>");
    if (title == QStringLiteral("工具")) return QStringLiteral("<path d='M14.5 6.5a4 4 0 0 0-5.3 5.3L4 17l3 3 5.2-5.2a4 4 0 0 0 5.3-5.3l-2.5 2.5-2.5-.5-.5-2.5z'/>");
    if (title == QStringLiteral("帮助")) return QStringLiteral("<circle cx='12' cy='12' r='8.5'/><path d='M9.6 9.5a2.5 2.5 0 0 1 4.8.8c0 1.7-2.4 2-2.4 3.7M12 17h.01'/>");
    return QString();
}

QPixmap strokeIcon(const QString &paths, const QColor &color, int size, qreal ratio) {
    const QString svg = QStringLiteral("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='%1' stroke-width='1.8' stroke-linecap='round' stroke-linejoin='round'>%2</svg>").arg(color.name(), paths);
    QSvgRenderer renderer(svg.toUtf8());
    QPixmap pixmap(QSize(size, size) * ratio);
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    renderer.render(&painter, QRectF(0, 0, size, size));
    return pixmap;
}

// 菜单栏图标层：覆盖在原菜单栏之上，只画图标、不接收鼠标；文字与点击仍由原菜单栏处理。
// （QMenuBar 一旦给菜单设图标就只显示图标、不显示文字，所以不改原动作的图标。）
class MenuBarIconLayer final : public QWidget {
public:
    explicit MenuBarIconLayer(QMenuBar *bar) : QWidget(bar), bar(bar) {
        setObjectName(QStringLiteral("MacLightMenuBarIcons"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        bar->installEventFilter(this);
        QObject::connect(bar, &QMenuBar::hovered, this, [this] { update(); });
        // 下拉菜单打开/关闭时当前高亮项会变化，图标颜色随之更新
        for (QAction *action : bar->actions()) if (QMenu *menu = action->menu()) {
            QObject::connect(menu, &QMenu::aboutToShow, this, [this] { update(); });
            QObject::connect(menu, &QMenu::aboutToHide, this, [this] { QTimer::singleShot(0, this, [this] { update(); }); });
        }
        sync();
    }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched == bar) {
            switch (event->type()) {
            case QEvent::Resize: case QEvent::Show: case QEvent::LayoutRequest: case QEvent::ActionChanged: case QEvent::Leave:
                QTimer::singleShot(0, this, [this] { sync(); });
                break;
            default: break;
            }
        }
        return false;
    }
    void paintEvent(QPaintEvent *) override {
        if (!bar) return;
        QPainter painter(this);
        const ThemeColors &c = themeColors();
        const qreal ratio = devicePixelRatioF();
        for (QAction *action : bar->actions()) {
            if (!action->menu() || !action->isVisible()) continue;
            const QString path = menuIconPath(action->text());
            if (path.isEmpty()) continue;
            const QRect box = bar->actionGeometry(action);
            if (box.isEmpty()) continue;
            const bool active = bar->activeAction() == action;
            const int size = 14;
            painter.drawPixmap(QRect(box.left() + 11, box.center().y() - size / 2 + 1, size, size), strokeIcon(path, active ? c.text : c.text2, size, ratio));
        }
    }
private:
    QPointer<QMenuBar> bar;
    void sync() {
        if (!bar) return;
        if (geometry() != bar->rect()) setGeometry(bar->rect());
        if (!isVisible()) show();
        raise();
        update();
    }
};

void tidyMenuBar(QMainWindow *main) {
    QMenuBar *bar = main->menuBar();
    if (!bar || bar->actions().isEmpty() || bar->property("maclightMenuBarTidied").toBool()) return;
    bar->setProperty("maclightMenuBarTidied", true);
    static const QRegularExpression mnemonic(QStringLiteral("^(.*?)\\s*\\(&(\\w)\\)\\s*$"));
    for (QAction *top : bar->actions()) {
        if (!top->menu()) continue;
        const QRegularExpressionMatch match = mnemonic.match(top->text());
        if (!match.hasMatch()) continue;
        top->setText(match.captured(1));
        // 文字里不再显示助记字母，Alt+字母 仍可打开对应菜单
        auto *shortcut = new QShortcut(QKeySequence(QStringLiteral("Alt+") + match.captured(2).toUpper()), main);
        shortcut->setObjectName(QStringLiteral("MacLightMenuShortcut"));
        const QPointer<QAction> action(top);
        const QPointer<QMenuBar> owner(bar);
        QObject::connect(shortcut, &QShortcut::activated, main, [action, owner] {
            if (!action || !owner || !action->menu()) return;
            owner->setActiveAction(action);
        });
    }
    new MenuBarIconLayer(bar);
}

// ---------- 3.7.7 下拉菜单统一为“富菜单”（方案 D）----------
// 每个菜单顶部加小标题；书签菜单的书签行显示头像、地址与连接状态；“连接”菜单增加“最近连接”。
// 原菜单项保留（书签行只是把原动作隐藏、在原位置放一行可点击的富行，点击仍触发原动作）。
class RichMenuRow final : public QWidget {
public:
    RichMenuRow(QWidget *parent, const QPixmap &badge, const QString &title, const QString &subtitle, const QString &trailing, const QColor &trailingColor, std::function<void()> run)
        : QWidget(parent), badge(badge), title(title), subtitle(subtitle), trailing(trailing), trailingColor(trailingColor), run(std::move(run)) {
        setObjectName(QStringLiteral("MacLightRichMenuRow"));
        setMouseTracking(true);
        setAttribute(Qt::WA_Hover, true);
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(subtitle.isEmpty() ? 32 : 40);
        setToolTip(subtitle.isEmpty() ? title : title + QLatin1Char('\n') + subtitle);
    }
    // 3.7.8：悬停时右侧显示“新标签”按钮；中键同样在新标签页连接；右键弹出书签菜单
    void setNewTab(std::function<void()> action) { runNewTab = std::move(action); }
    void setContext(std::function<void(const QPoint &)> action) { context = std::move(action); }
    QSize sizeHint() const override {
        const QFontMetrics metrics(font());
        const int trailingWidth = qMax(trailing.isEmpty() ? 0 : metrics.horizontalAdvance(trailing) + 16, runNewTab ? pillWidth() + 12 : 0);
        return QSize(qMin(360, 10 + 22 + 10 + qMax(metrics.horizontalAdvance(title), metrics.horizontalAdvance(subtitle)) + trailingWidth + 14), height());
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const ThemeColors &c = themeColors();
        if (underMouse()) { painter.setPen(Qt::NoPen); painter.setBrush(c.hover); painter.drawRoundedRect(QRectF(rect()).adjusted(2, 1, -2, -1), 7, 7); }
        const int side = 22;
        painter.drawPixmap(QRect(10, (height() - side) / 2, side, side), badge);
        QFont titleFont = font();
        int right = width() - 10;
        if (underMouse() && runNewTab) {
            const QRect pill = pillRect();
            painter.setPen(QPen(overPill ? c.accent : c.border, 1));
            painter.setBrush(overPill ? c.accent : c.surface2);
            painter.drawRoundedRect(QRectF(pill).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
            const QColor ink = overPill ? QColor(Qt::white) : c.text2;
            painter.drawPixmap(QRect(pill.left() + 7, pill.center().y() - 6, 13, 13), strokeIcon(QStringLiteral("<rect x='3' y='6' width='13' height='13' rx='2.5'/><path d='M8 3h10a3 3 0 0 1 3 3v10M9.5 10v5M7 12.5h5'/>"), ink, 13, devicePixelRatioF()));
            QFont small = font(); small.setPixelSize(11);
            painter.setFont(small); painter.setPen(ink);
            painter.drawText(pill.adjusted(24, 0, -7, 0), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("新标签"));
            right = pill.left() - 8;
        } else if (!trailing.isEmpty()) {
            QFont small = font(); small.setPixelSize(11);
            painter.setFont(small); painter.setPen(trailingColor);
            const int w = QFontMetrics(small).horizontalAdvance(trailing);
            painter.drawText(QRect(right - w, 0, w, height()), Qt::AlignVCenter | Qt::AlignRight, trailing);
            right -= w + 10;
        }
        const int left = 52;   // 与原菜单项文字左边对齐
        painter.setFont(titleFont);
        painter.setPen(underMouse() ? c.text : c.text2);
        const QFontMetrics metrics(titleFont);
        if (subtitle.isEmpty()) {
            painter.drawText(QRect(left, 0, right - left, height()), Qt::AlignVCenter | Qt::AlignLeft, metrics.elidedText(title, Qt::ElideRight, right - left));
        } else {
            painter.drawText(QRect(left, 4, right - left, 18), Qt::AlignVCenter | Qt::AlignLeft, metrics.elidedText(title, Qt::ElideRight, right - left));
            QFont small = font(); small.setPixelSize(11);
            painter.setFont(small); painter.setPen(c.faint);
            painter.drawText(QRect(left, 21, right - left, 15), Qt::AlignVCenter | Qt::AlignLeft, QFontMetrics(small).elidedText(subtitle, Qt::ElideRight, right - left));
        }
    }
    void enterEvent(QEvent *event) override { update(); QWidget::enterEvent(event); }
    void leaveEvent(QEvent *event) override { overPill = false; update(); QWidget::leaveEvent(event); }
    void mouseMoveEvent(QMouseEvent *event) override {
        const bool over = runNewTab && pillRect().contains(event->pos());
        if (over != overPill) { overPill = over; update(); }
        QWidget::mouseMoveEvent(event);
    }
    void mousePressEvent(QMouseEvent *event) override { event->accept(); }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (!rect().contains(event->pos())) return;
        if (event->button() == Qt::RightButton) { if (context) context(event->globalPos()); return; }
        std::function<void()> action;
        if (event->button() == Qt::LeftButton) action = runNewTab && pillRect().contains(event->pos()) ? runNewTab : run;
        else if (event->button() == Qt::MiddleButton) action = runNewTab;
        if (!action) return;
        // 关闭整条菜单链后再执行，避免原动作在菜单仍打开时弹出窗口
        while (QWidget *popup = QApplication::activePopupWidget()) popup->close();
        QTimer::singleShot(0, qApp, action);
    }
private:
    std::function<void()> runNewTab;
    std::function<void(const QPoint &)> context;
    bool overPill = false;
    int pillWidth() const { QFont small = font(); small.setPixelSize(11); return QFontMetrics(small).horizontalAdvance(QStringLiteral("新标签")) + 31; }
    QRect pillRect() const { const int w = pillWidth(); return QRect(width() - 10 - w, (height() - 22) / 2, w, 22); }
    QPixmap badge;
    QString title, subtitle, trailing;
    QColor trailingColor;
    std::function<void()> run;
};

void closeAllPopups() { while (QWidget *popup = QApplication::activePopupWidget()) popup->close(); }

QWidgetAction *richAction(QMenu *menu, QWidget *widget) {
    auto *action = new QWidgetAction(menu);
    action->setDefaultWidget(widget);
    action->setProperty("maclightRichRow", true);
    return action;
}

QWidgetAction *sectionAction(QMenu *menu, const QString &text) {
    auto *label = new QLabel(text, menu);
    label->setObjectName(QStringLiteral("MacLightMenuSection"));
    label->setStyleSheet(QStringLiteral("QLabel#MacLightMenuSection{color:%1;font-size:11px;padding:5px 10px 3px 10px;background:transparent;}").arg(themeColors().faint.name()));
    QWidgetAction *action = richAction(menu, label);
    action->setProperty("maclightSection", true);
    return action;
}

void removeRichActions(QMenu *menu) {
    for (QAction *action : menu->actions()) if (action->property("maclightRichRow").toBool()) { menu->removeAction(action); action->deleteLater(); }
}

// 菜单顶部的小标题（只加一次；书签菜单每次重建后重新加）
void ensureSection(QMenu *menu, const QString &title) {
    const QList<QAction *> actions = menu->actions();
    if (!actions.isEmpty() && actions.first()->property("maclightSection").toBool()) return;
    menu->insertAction(actions.isEmpty() ? nullptr : actions.first(), sectionAction(menu, title));
}

QPixmap dotBadge(const QColor &color, qreal ratio) {
    QPixmap pixmap(QSize(22, 22) * ratio);
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen); painter.setBrush(color);
    painter.drawEllipse(QRectF(7, 7, 8, 8));
    return pixmap;
}

// 3.7.9：启动后首次弹出时，菜单窗口按样式生效前的尺寸定宽，而菜单项已按生效后的布局排好，
// 右侧一截（「新标签」按钮、子菜单箭头、圆角）会被切掉。弹出后核对一次，窗口窄于布局就补齐。
void fitMenuAfterShow(QMenu *menu) {
    const QPointer<QMenu> guarded(menu);
    QTimer::singleShot(0, menu, [guarded] {
        if (!guarded || !guarded->isVisible()) return;
        const QSize wanted = guarded->sizeHint();
        if (wanted.width() <= guarded->width() && wanted.height() <= guarded->height()) return;
        QRect target(guarded->pos(), wanted.expandedTo(guarded->size()));
        if (QScreen *screen = guarded->screen()) {
            const QRect area = screen->availableGeometry();
            if (target.right() > area.right()) target.moveRight(area.right());
            if (target.bottom() > area.bottom()) target.moveBottom(area.bottom());
            target.moveLeft(qMax(area.left(), target.left()));
            target.moveTop(qMax(area.top(), target.top()));
        }
        guarded->setGeometry(target);
    });
}

void decorateBookmarkMenu(QMenu *menu, bool top) {
    installBookmarkTracking(menu);
    removeRichActions(menu);
    fitMenuAfterShow(menu);
    const ThemeColors &c = themeColors();
    const qreal ratio = menu->devicePixelRatioF();
    if (top) ensureSection(menu, QStringLiteral("书签"));
    for (QAction *action : menu->actions()) {
        if (action->isSeparator() || action->property("maclightRichRow").toBool()) continue;
        if (QMenu *sub = action->menu()) {
            // 文件夹：子菜单显示时同样换成富行
            action->setIcon(QIcon(strokeIcon(QStringLiteral("<path d='M3.5 7.5a2 2 0 0 1 2-2h4l2 2h7a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2h-13a2 2 0 0 1-2-2z'/>"), c.text2, 15, ratio)));
            if (!sub->property("maclightRichHooked").toBool()) {
                sub->setProperty("maclightRichHooked", true);
                const QPointer<QMenu> guarded(sub);
                QObject::connect(sub, &QMenu::aboutToShow, sub, [guarded] { if (guarded) decorateBookmarkMenu(guarded, false); });
            }
            continue;
        }
        const QString id = action->data().toString();
        if (id.isEmpty()) continue;
        QString name = action->text(); name.remove(QLatin1Char('&'));
        const int state = bookmarkState(id);
        auto *row = new RichMenuRow(menu, bookmarkBadge(name, 22, ratio, menu->font()), name, bookmarkAddress(id),
            state == 1 ? QStringLiteral("● 已连接") : state == 2 ? QStringLiteral("连接已丢失") : QString(), state == 1 ? c.talk : c.warn,
            [id] { openBookmark(id); });
        row->setNewTab([id] { connectBookmark(id, true); });
        row->setContext([id](const QPoint &at) { execBookmarkMenu(id, at, closeAllPopups); });
        menu->insertAction(action, richAction(menu, row));
        action->setVisible(false);
    }
}

void decorateConnectMenu(QMenu *menu) {
    removeRichActions(menu);
    fitMenuAfterShow(menu);
    ensureSection(menu, QStringLiteral("连接"));
    const QVector<RecentServer> recent = recentServers(3);
    if (recent.isEmpty()) return;
    // “最近连接”放在“退出”前的分隔线之前
    QAction *before = nullptr;
    const QList<QAction *> actions = menu->actions();
    for (int i = actions.size() - 1; i >= 0; --i) if (actions[i]->isSeparator()) { before = actions[i]; break; }
    const qreal ratio = menu->devicePixelRatioF();
    QAction *separator = new QAction(menu);
    separator->setSeparator(true);
    separator->setProperty("maclightRichRow", true);
    menu->insertAction(before, separator);
    menu->insertAction(before, sectionAction(menu, QStringLiteral("最近连接")));
    for (const RecentServer &server : recent) {
        const int state = bookmarkState(server.bookmarkId);
        const ThemeColors &c = themeColors();
        auto *row = new RichMenuRow(menu, bookmarkBadge(server.name, 22, ratio, menu->font()), server.name,
            server.address.isEmpty() ? bookmarkAddress(server.bookmarkId) : server.address,
            state == 1 ? QStringLiteral("● 已连接") : QString(), c.talk, [server] { connectRecent(server); });
        row->setNewTab([server] { connectRecent(server, true); });
        if (!server.bookmarkId.isEmpty()) { const QString id = server.bookmarkId; row->setContext([id](const QPoint &at) { execBookmarkMenu(id, at, closeAllPopups); }); }
        menu->insertAction(before, richAction(menu, row));
    }
}

// 菜单栏各菜单接入富菜单样式
void installRichMenus(QMainWindow *main) {
    QMenuBar *bar = main->menuBar();
    if (!bar || bar->actions().isEmpty() || bar->property("maclightRichMenus").toBool()) return;
    bar->setProperty("maclightRichMenus", true);
    for (QAction *top : bar->actions()) {
        QMenu *menu = top->menu();
        if (!menu) continue;
        QString title = top->text(); title.remove(QLatin1Char('&'));
        const int bracket = title.indexOf(QLatin1Char('('));
        if (bracket > 0) title = title.left(bracket).trimmed();
        const QPointer<QMenu> guarded(menu);
        if (menu->inherits("com::teamspeak::ui::BookmarksMenu") || title == QStringLiteral("书签")) {
            // 原书签菜单在 aboutToShow 中重建菜单项；本连接在其后执行
            QObject::connect(menu, &QMenu::aboutToShow, menu, [guarded] { if (guarded) decorateBookmarkMenu(guarded, true); });
        } else if (title == QStringLiteral("连接")) {
            QObject::connect(menu, &QMenu::aboutToShow, menu, [guarded] { if (guarded) decorateConnectMenu(guarded); });
        } else {
            QObject::connect(menu, &QMenu::aboutToShow, menu, [guarded, title] {
                if (!guarded) return;
                fitMenuAfterShow(guarded);
                ensureSection(guarded, title);
                if (title == QStringLiteral("自己"))
                    for (QAction *action : guarded->actions()) {
                        QString text = action->text(); text.remove(QLatin1Char('&'));
                        if (text.startsWith(QStringLiteral("设置离开"))) action->setIcon(QIcon(dotBadge(themeColors().away.isValid() ? themeColors().away : themeColors().warn, guarded->devicePixelRatioF())));
                    }
            });
        }
    }
}
// ---------- 3.7.6 书签管理（方案 B）：卡片网格 + 右侧编辑面板 ----------
// 原书签树仍保留（隐藏）并作为数据来源与当前项；编辑面板就是原右侧表单，保存走原“应用”，删除/新建走原按钮。
// 书签树数据角色（原客户端 BookmarksTreeModel）：257 类型、258 名称、259 唯一标识、261 地址、262 端口。
constexpr int RoleName = Qt::UserRole + 2;
constexpr int RoleId = Qt::UserRole + 3;
constexpr int RoleAddress = Qt::UserRole + 5;
constexpr int RolePort = Qt::UserRole + 6;

class BookmarkGrid final : public QWidget {
public:
    BookmarkGrid(QWidget *manager, QTreeView *tree, QTreeView *remote, QWidget *panel, QDialogButtonBox *buttons, QAbstractButton *addButton, QAbstractButton *folderButton, QAbstractButton *removeButton)
        : QWidget(nullptr), manager(manager), tree(tree), remote(remote), panel(panel), buttons(buttons), addButton(addButton), folderButton(folderButton), removeButton(removeButton) {
        setObjectName(QStringLiteral("MacLightBookmarkGrid"));
        setAttribute(Qt::WA_StyledBackground, true);
        auto *column = new QVBoxLayout(this);
        column->setContentsMargins(18, 16, 18, 16);
        column->setSpacing(12);
        auto *top = new QHBoxLayout;
        top->setSpacing(10);
        search = new QLineEdit(this);
        search->setObjectName(QStringLiteral("MacLightBookmarkSearch"));
        search->setPlaceholderText(QStringLiteral("搜索书签"));
        search->setClearButtonEnabled(true);
        search->setFixedWidth(280);
        folders = new QComboBox(this);
        folders->setObjectName(QStringLiteral("MacLightBookmarkFolders"));
        folders->setMinimumWidth(130);
        editFolder = new QPushButton(QStringLiteral("编辑文件夹"), this);
        editFolder->setObjectName(QStringLiteral("MacLightBookmarkGhost"));
        auto *add = new QPushButton(QStringLiteral("＋ 添加书签"), this);
        add->setObjectName(QStringLiteral("MacLightBookmarkPrimary"));
        for (QPushButton *b : {editFolder, add}) { b->setCursor(Qt::PointingHandCursor); b->setAutoDefault(false); }
        top->addWidget(search); top->addWidget(folders); top->addWidget(editFolder); top->addStretch(1); top->addWidget(add);
        column->addLayout(top);
        auto *scroll = new QScrollArea(this);
        scroll->setObjectName(QStringLiteral("MacLightBookmarkScroll"));
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        content = new QWidget(scroll);
        content->setObjectName(QStringLiteral("MacLightBookmarkCards"));
        grid = new QGridLayout(content);
        grid->setContentsMargins(0, 0, 4, 0);
        grid->setSpacing(12);
        scroll->setWidget(content);
        column->addWidget(scroll, 1);
        empty = new QLabel(this);
        empty->setObjectName(QStringLiteral("MacLightBookmarkEmpty"));
        empty->setAlignment(Qt::AlignCenter);
        column->addWidget(empty, 1);
        this->scroll = scroll;

        QObject::connect(search, &QLineEdit::textChanged, this, [this] { rebuild(); });
        QObject::connect(folders, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
            if (folders->itemData(index).toString() == QLatin1String("#new")) { folders->setCurrentIndex(qMax(0, lastFolder)); createFolder(); return; }
            lastFolder = index; rebuild();
        });
        QObject::connect(editFolder, &QPushButton::clicked, this, [this] { const QModelIndex folder = findById(folders->currentData().toString()); if (folder.isValid()) openEditor(folder); });
        QObject::connect(add, &QPushButton::clicked, this, [this] { createBookmark(); });
        // 本地书签与已同步（myTeamSpeak）书签两棵树都作为数据来源
        for (QTreeView *view : trees()) if (QAbstractItemModel *model = view->model()) {
            QObject::connect(model, &QAbstractItemModel::rowsInserted, this, [this] { scheduleRebuild(); });
            QObject::connect(model, &QAbstractItemModel::rowsRemoved, this, [this] { scheduleRebuild(); });
            QObject::connect(model, &QAbstractItemModel::dataChanged, this, [this] { scheduleRebuild(); });
            QObject::connect(model, &QAbstractItemModel::modelReset, this, [this] { scheduleRebuild(); });
            QObject::connect(model, &QAbstractItemModel::layoutChanged, this, [this] { scheduleRebuild(); });
        }
        rebuild();
    }
    void closeEditor() { if (panel) panel->hide(); editingId.clear(); rebuild(); }
    // 3.7.8：右键“编辑书签…”打开窗口后直接展开该书签的编辑面板
    bool editById(const QString &id) {
        const QModelIndex target = findById(id);
        if (!target.isValid()) return false;
        openEditor(target);
        return true;
    }
    // 保存：原“应用”写入；没有应用按钮时退回“确定”
    void save() {
        if (!buttons) return;
        if (QAbstractButton *apply = buttons->button(QDialogButtonBox::Apply)) apply->click();
        else if (QAbstractButton *ok = buttons->button(QDialogButtonBox::Ok)) { ok->click(); return; }
        closeEditor();
    }
    void removeCurrent() {
        if (!removeButton || !removeButton->isEnabled()) return;
        removeButton->click();
        QTimer::singleShot(0, this, [this] { closeEditor(); });
    }
protected:
    void resizeEvent(QResizeEvent *event) override {
        QWidget::resizeEvent(event);
        const int columns = qMax(1, (width() - 36 + 12) / 262);
        if (columns != lastColumns) { lastColumns = columns; rebuild(); }
    }
private:
    QPointer<QWidget> manager;
    QPointer<QTreeView> tree;      // 本地书签树（添加书签/文件夹默认放这里）
    QPointer<QTreeView> remote;    // 已同步书签树
    QList<QTreeView *> trees() const {
        QList<QTreeView *> list;
        for (QTreeView *view : {tree.data(), remote.data()}) if (view && view->model()) list << view;
        return list;
    }
    QTreeView *treeFor(const QModelIndex &index) const {
        for (QTreeView *view : trees()) if (view->model() == index.model()) return view;
        return tree;
    }
    QPointer<QWidget> panel;
    QPointer<QDialogButtonBox> buttons;
    QPointer<QAbstractButton> addButton, folderButton, removeButton;
    QLineEdit *search = nullptr;
    QComboBox *folders = nullptr;
    QPushButton *editFolder = nullptr;
    QWidget *content = nullptr;
    QScrollArea *scroll = nullptr;
    QGridLayout *grid = nullptr;
    QLabel *empty = nullptr;
    QString editingId;
    int lastColumns = 3;
    int lastFolder = 0;
    bool rebuildQueued = false;

    static bool isFolder(const QModelIndex &index) {
        // 有子项的一定是文件夹；文件夹项完全没有地址/端口数据（书签即使地址为空也带这两项）。
        // 注意：不要读取类型角色 257，打开书签窗口时读取它会导致原客户端崩溃（实测）。
        return index.model()->rowCount(index) > 0 || (!index.data(RoleAddress).isValid() && !index.data(RolePort).isValid());
    }
    void scheduleRebuild() {
        if (rebuildQueued) return;
        rebuildQueued = true;
        QTimer::singleShot(50, this, [this] { rebuildQueued = false; rebuild(); });
    }
    QModelIndex findById(const QString &id) const {
        if (id.isEmpty()) return QModelIndex();
        for (QTreeView *view : trees()) { const QModelIndex found = findIn(view->model(), id, QModelIndex()); if (found.isValid()) return found; }
        return QModelIndex();
    }
    static QModelIndex findIn(QAbstractItemModel *model, const QString &id, const QModelIndex &parent) {
        for (int row = 0; row < model->rowCount(parent); ++row) {
            const QModelIndex index = model->index(row, 0, parent);
            if (index.data(RoleId).toString() == id) return index;
            const QModelIndex inner = findIn(model, id, index);
            if (inner.isValid()) return inner;
        }
        return QModelIndex();
    }
    static void collect(QAbstractItemModel *model, const QModelIndex &parent, QList<QModelIndex> &bookmarks, QList<QPair<QString, QString>> &folderList, int depth) {
        for (int row = 0; row < model->rowCount(parent); ++row) {
            const QModelIndex index = model->index(row, 0, parent);
            if (isFolder(index)) {
                folderList << qMakePair(QString(depth * 2, QLatin1Char(' ')) + index.data(RoleName).toString(), index.data(RoleId).toString());
                collect(model, index, bookmarks, folderList, depth + 1);
            } else bookmarks << index;
        }
    }
    void rebuild() {
        if (trees().isEmpty()) return;
        QList<QModelIndex> all;
        QList<QPair<QString, QString>> folderList;
        for (QTreeView *view : trees()) collect(view->model(), QModelIndex(), all, folderList, 0);
        // 文件夹下拉：全部 + 各文件夹 + 新建文件夹…
        const QString selectedFolder = folders->currentData().toString();
        {
            const QSignalBlocker block(folders);
            folders->clear();
            folders->addItem(QStringLiteral("全部"), QString());
            for (const auto &folder : folderList) folders->addItem(folder.first, folder.second);
            folders->addItem(QStringLiteral("＋ 新建文件夹…"), QStringLiteral("#new"));
            const int keep = folders->findData(selectedFolder);
            folders->setCurrentIndex(keep >= 0 ? keep : 0);
            lastFolder = folders->currentIndex();
        }
        editFolder->setVisible(!folders->currentData().toString().isEmpty());
        // 当前筛选：文件夹（含子文件夹）+ 搜索名称或地址
        QList<QModelIndex> shown;
        const QModelIndex folderIndex = findById(folders->currentData().toString());
        const QString needle = search->text().trimmed();
        for (const QModelIndex &index : all) {
            if (folderIndex.isValid()) {
                bool inside = false;
                for (QModelIndex up = index.parent(); up.isValid(); up = up.parent()) if (up == folderIndex) { inside = true; break; }
                if (!inside) continue;
            }
            if (!needle.isEmpty() && !index.data(RoleName).toString().contains(needle, Qt::CaseInsensitive) && !index.data(RoleAddress).toString().contains(needle, Qt::CaseInsensitive)) continue;
            shown << index;
        }
        while (QLayoutItem *item = grid->takeAt(0)) { delete item->widget(); delete item; }
        const int columns = lastColumns;
        for (int i = 0; i < shown.size(); ++i) { QWidget *item = card(shown[i]); grid->addWidget(item, i / columns, i % columns); item->show(); }
        // 列数随宽度变化：先清掉上次布局留下的列/行拉伸，避免出现空列把卡片挤窄
        for (int c = 0; c < 12; ++c) grid->setColumnStretch(c, c < columns ? 1 : 0);
        for (int r = 0; r < 200; ++r) grid->setRowStretch(r, 0);
        grid->setRowStretch(shown.size() / columns + 1, 1);
        // 没有卡片时隐藏滚动区，让提示文字居中
        scroll->setVisible(!shown.isEmpty());
        empty->setVisible(shown.isEmpty());
        empty->setText(all.isEmpty() ? QStringLiteral("还没有书签，点右上角“添加书签”创建一个") : QStringLiteral("没有符合条件的书签"));
    }
    QWidget *card(const QModelIndex &index) {
        const QString name = index.data(RoleName).toString();
        const QString id = index.data(RoleId).toString();
        const uint port = index.data(RolePort).toUInt();
        QString address = index.data(RoleAddress).toString();
        if (port && port != 9987 && !address.contains(QLatin1Char(':'))) address += QStringLiteral(":%1").arg(port);
        auto *frame = new QFrame(content);
        frame->setObjectName(QStringLiteral("MacLightBookmarkCard"));
        frame->setProperty("maclightSelected", !editingId.isEmpty() && id == editingId);
        frame->setFixedHeight(108);
        auto *layout = new QVBoxLayout(frame);
        layout->setContentsMargins(14, 14, 14, 14);
        layout->setSpacing(10);
        auto *head = new QHBoxLayout; head->setSpacing(10);
        auto *badge = new QLabel(frame);
        badge->setPixmap(bookmarkBadge(name, 40, devicePixelRatioF(), font()));
        badge->setFixedSize(40, 40);
        auto *texts = new QVBoxLayout; texts->setSpacing(2);
        auto *title = new QLabel(name, frame); title->setObjectName(QStringLiteral("MacLightBookmarkCardTitle"));
        auto *sub = new QLabel(address, frame); sub->setObjectName(QStringLiteral("MacLightBookmarkCardAddress"));
        title->setMinimumWidth(10); sub->setMinimumWidth(10);
        title->setToolTip(name); sub->setToolTip(address);
        texts->addWidget(title); texts->addWidget(sub);
        head->addWidget(badge); head->addLayout(texts, 1);
        layout->addLayout(head);
        auto *row = new QHBoxLayout; row->setSpacing(6);
        auto *connect = new QPushButton(QStringLiteral("连接"), frame);
        connect->setObjectName(QStringLiteral("MacLightBookmarkCardConnect"));
        auto *edit = new QPushButton(QStringLiteral("编辑"), frame);
        edit->setObjectName(QStringLiteral("MacLightBookmarkCardEdit"));
        for (QPushButton *b : {connect, edit}) { b->setCursor(Qt::PointingHandCursor); b->setAutoDefault(false); b->setFocusPolicy(Qt::NoFocus); }
        row->addWidget(connect, 1); row->addWidget(edit);
        layout->addLayout(row);
        QObject::connect(edit, &QPushButton::clicked, this, [this, id] { const QModelIndex target = findById(id); if (target.isValid()) openEditor(target); });
        QObject::connect(connect, &QPushButton::clicked, this, [this, id] { connectTo(id); });
        return frame;
    }
    // 选中原书签树中的项，原窗口随之把它的设置载入右侧表单
    void select(const QModelIndex &index) {
        QTreeView *view = treeFor(index);
        if (!view) return;
        view->setFocus(Qt::OtherFocusReason);   // 原窗口的增删按钮作用于当前焦点所在的树
        view->setCurrentIndex(index);
        if (view->selectionModel()) view->selectionModel()->select(index, QItemSelectionModel::ClearAndSelect);
        QMetaObject::invokeMethod(view, "clicked", Qt::DirectConnection, Q_ARG(QModelIndex, index));
    }
    void openEditor(const QModelIndex &index) {
        select(index);
        editingId = index.data(RoleId).toString();
        const bool folder = isFolder(index);
        if (panel) {
            if (auto *heading = panel->findChild<QLabel *>(QStringLiteral("MacLightBookmarkPanelTitle"))) heading->setText(folder ? QStringLiteral("编辑文件夹") : QStringLiteral("编辑书签"));
            panel->show();
        }
        rebuild();
    }
    void createBookmark() {
        if (!addButton) return;
        // 正在按文件夹筛选时，新书签放进该文件夹（原窗口把新书签加到当前选中的文件夹里）
        // 未筛选时放进本地书签树
        const QModelIndex folder = findById(folders->currentData().toString());
        QTreeView *target = folder.isValid() ? treeFor(folder) : tree.data();
        if (folder.isValid()) select(folder); else if (target) target->setFocus(Qt::OtherFocusReason);
        addButton->click();
        openCurrent(target);
    }
    void createFolder() {
        if (!folderButton || !tree) return;
        tree->setFocus(Qt::OtherFocusReason);
        folderButton->click();
        openCurrent(tree);
    }
    // 原窗口新建后会选中新项：随后打开它的编辑面板
    void openCurrent(QTreeView *view) {
        const QPointer<QTreeView> guard(view);
        QTimer::singleShot(0, this, [this, guard] { if (guard && guard->currentIndex().isValid()) openEditor(guard->currentIndex()); });
    }
    // 连接：先保存（应用）并关闭窗口，再触发书签菜单里同名的原连接动作
    void connectTo(const QString &id) {
        if (buttons) {
            if (QAbstractButton *ok = buttons->button(QDialogButtonBox::Ok)) ok->click();
        }
        QTimer::singleShot(250, qApp, [id] { connectBookmark(id); });
    }
};

void tidyBookmarksManager(QWidget *manager) {
    if (manager->property("maclightBookmarksTidied").toBool()) return;
    auto *splitter = manager->findChild<QSplitter *>(QStringLiteral("bookmarksSplitter"));
    auto *left = manager->findChild<QWidget *>(QStringLiteral("layoutWidget_2"));
    auto *right = manager->findChild<QWidget *>(QStringLiteral("layoutWidget_3"));
    auto *tree = manager->findChild<QTreeView *>(QStringLiteral("localTreeView"));
    auto *buttons = manager->findChild<QDialogButtonBox *>(QStringLiteral("buttonBox"));
    auto *addButton = manager->findChild<QAbstractButton *>(QStringLiteral("newBookmarkButton"));
    auto *folderButton = manager->findChild<QAbstractButton *>(QStringLiteral("newBookmarkFolderButton"));
    auto *removeButton = manager->findChild<QAbstractButton *>(QStringLiteral("removeBookmarkButton"));
    auto *advanced = manager->findChild<QLabel *>(QStringLiteral("basicAdvancedLabel"));
    if (!splitter || !left || !right || !tree || !buttons || !addButton || !folderButton || !removeButton || !advanced) return;
    manager->setProperty("maclightBookmarksTidied", true);
    if (QWidget *banner = manager->findChild<QWidget *>(QStringLiteral("bookmarksBanner"))) banner->hide();
    const auto field = [manager](const char *name) { return manager->findChild<QWidget *>(QLatin1String(name)); };

    // 右侧编辑面板：标题 + 可滚动的字段 + 底部删除/保存。字段控件就是原表单控件（只移动位置）。
    auto *panel = new QWidget;
    panel->setObjectName(QStringLiteral("MacLightBookmarkPanel"));
    panel->setAttribute(Qt::WA_StyledBackground, true);
    panel->setFixedWidth(360);
    auto *panelColumn = new QVBoxLayout(panel);
    panelColumn->setContentsMargins(16, 14, 16, 14);
    panelColumn->setSpacing(8);
    auto *head = new QHBoxLayout;
    auto *heading = new QLabel(QStringLiteral("编辑书签"), panel);
    heading->setObjectName(QStringLiteral("MacLightBookmarkPanelTitle"));
    auto *closePanel = new QPushButton(panel);
    closePanel->setIcon(QIcon(strokeIcon(QStringLiteral("<path d=\x27M7 7l10 10M17 7L7 17\x27/>"), themeColors().muted, 14, panel->devicePixelRatioF())));
    closePanel->setIconSize(QSize(14, 14));
    closePanel->setObjectName(QStringLiteral("MacLightBookmarkPanelClose"));
    closePanel->setFixedSize(26, 26);
    closePanel->setCursor(Qt::PointingHandCursor);
    closePanel->setToolTip(QStringLiteral("收起编辑面板"));
    head->addWidget(heading); head->addStretch(1); head->addWidget(closePanel);
    panelColumn->addLayout(head);
    auto *scroll = new QScrollArea(panel);
    scroll->setObjectName(QStringLiteral("MacLightBookmarkPanelScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    delete right->layout();
    auto *fields = new QVBoxLayout(right);
    fields->setContentsMargins(0, 0, 6, 0);
    fields->setSpacing(4);
    for (const char *name : {"labelWidget", "addressWidget", "nicknameWidget", "defaultChannelWidget", "defaultChannelPasswordWidget", "serverPasswordWidget"})
        if (QWidget *w = field(name)) fields->addWidget(w);
    // 原“高级”链接仍由原窗口切换基本/高级（显示或隐藏下面这些原控件）
    fields->addSpacing(6);
    fields->addWidget(advanced, 0, Qt::AlignLeft);
    for (const char *name : {"identityWidget", "phoneticNicknameWidget", "soundPackWidget", "hotkeyProfileWidget", "playbackProfileWidget", "captureProfileWidget", "extraOptionsWidget"})
        if (QWidget *w = field(name)) fields->addWidget(w);
    fields->addStretch(1);
    scroll->setWidget(right);
    panelColumn->addWidget(scroll, 1);
    auto *footer = new QHBoxLayout;
    footer->setSpacing(8);
    auto *remove = new QPushButton(QStringLiteral("删除"), panel);
    remove->setObjectName(QStringLiteral("MacLightBookmarkDanger"));
    auto *save = new QPushButton(QStringLiteral("保存"), panel);
    save->setObjectName(QStringLiteral("MacLightBookmarkPrimary"));
    for (QPushButton *b : {remove, save}) { b->setCursor(Qt::PointingHandCursor); b->setAutoDefault(false); }
    footer->addWidget(remove); footer->addStretch(1); footer->addWidget(save);
    panelColumn->addLayout(footer);

    // 左侧原书签树与按钮整体隐藏（仍在窗口中作为数据来源）；原确定/取消/应用按钮隐藏，由“保存”“连接”调用
    left->hide();
    buttons->hide();
    for (QAbstractButton *b : {addButton, folderButton, removeButton}) b->hide();
    auto *grid = new BookmarkGrid(manager, tree, manager->findChild<QTreeView *>(QStringLiteral("remoteTreeView")), panel, buttons, addButton, folderButton, removeButton);
    splitter->insertWidget(0, grid);
    splitter->addWidget(panel);
    splitter->setChildrenCollapsible(false);
    splitter->setHandleWidth(1);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(splitter->indexOf(panel), 0);
    panel->hide();
    // 分隔器里原有的其它栏（本地书签树、已同步的书签等）全部隐藏，只保留卡片网格与编辑面板
    for (int i = 0; i < splitter->count(); ++i) if (QWidget *w = splitter->widget(i)) if (w != grid && w != panel) w->hide();
    const QPointer<BookmarkGrid> guard(grid);
    QObject::connect(closePanel, &QPushButton::clicked, grid, [guard] { if (guard) guard->closeEditor(); });
    QObject::connect(save, &QPushButton::clicked, grid, [guard] { if (guard) guard->save(); });
    QObject::connect(remove, &QPushButton::clicked, grid, [guard] { if (guard) guard->removeCurrent(); });
    manager->setMinimumSize(760, 520);
    if (manager->width() < 1100 || manager->height() < 640) manager->resize(qMax(manager->width(), 1100), qMax(manager->height(), 660));
}

class BookmarkController final : public QObject {
public:
    BookmarkController() : QObject(qApp) { setObjectName(QStringLiteral("maclightBookmarkController")); qApp->installEventFilter(this); schedule(); }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        // 书签窗口在 Show 事件里同步改版（Qt 先发 Show 再真正显示窗口），避免先闪一下旧布局
        if (event->type() == QEvent::Show && watched->isWidgetType() && watched->inherits("com::teamspeak::ui::BookmarksManager"))
            tidyBookmarksManager(static_cast<QWidget *>(watched));
        switch (event->type()) { case QEvent::Show: case QEvent::Polish: schedule(); break; default: break; }
        return false;
    }
private:
    bool queued = false;
    void schedule() {
        if (queued || QCoreApplication::closingDown()) return;
        queued = true;
        QTimer::singleShot(0, this, [this] { queued = false; attach(); });
    }
    void attach() {
        for (QWidget *window : QApplication::topLevelWidgets()) {
            if (window->inherits("MainWindow")) if (auto *main = qobject_cast<QMainWindow *>(window)) { tidyMenuBar(main); installRichMenus(main); }
            if (window->inherits("com::teamspeak::ui::BookmarksManager")) tidyBookmarksManager(window);
        }
    }
};

} // namespace

bool installBookmarkAppearance() {
    if (!qApp || qApp->findChild<QObject *>(QStringLiteral("maclightBookmarkController"), Qt::FindDirectChildrenOnly)) return false;
    new BookmarkController;
    setBookmarkEditorOpener([](const QString &id) {
        for (QWidget *window : QApplication::topLevelWidgets()) {
            if (!window->isVisible() || !window->inherits("com::teamspeak::ui::BookmarksManager")) continue;
            if (auto *grid = dynamic_cast<BookmarkGrid *>(window->findChild<QWidget *>(QStringLiteral("MacLightBookmarkGrid")))) return grid->editById(id);
        }
        return false;
    });
    return true;
}
