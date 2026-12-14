#include "WorkspaceLayout.h"
#include "ThemeEngine.h"
#include "NativeAvatar.h"
#include "BackgroundAppearance.h"
#include "BookmarkData.h"
#include "VoiceMode.h"
#include <QtCore/QElapsedTimer>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QSaveFile>
#include <QtGui/QTextDocument>

#include <functional>

#include <QtCore/QCoreApplication>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtGui/QFont>
#include <QtGui/QIcon>
#include <QtGui/QIconEngine>
#include <QtGui/QImageReader>
#include <QtGui/QMouseEvent>
#include <QtGui/QMovie>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QStandardItemModel>
#include <QtWidgets/QAction>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QScrollArea>
#include <QtGui/QScreen>
#include <QtWidgets/QWidgetAction>
#include <QtCore/QSet>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QCursor>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStyle>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTextEdit>
#include <QtWidgets/QToolBar>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QTreeView>
#include <QtSvg/QSvgRenderer>

namespace {
const char *const RailName = "MacLightServerRail";
const char *const SideName = "MacLightSideColumn";
const char *const InspectorName = "MacLightInspector";
const char *const DockName = "MacLightVoiceDock";

int bounded(const QJsonObject &object, const char *key, int fallback, int minimum, int maximum) {
    return qBound(minimum, object.value(QLatin1String(key)).toInt(fallback), maximum);
}

QString plainText(QString text) {
    text.remove(QLatin1Char('&'));
    const int bracket = text.indexOf(QLatin1Char('('));
    return bracket > 0 ? text.left(bracket).trimmed() : text.trimmed();
}

// 原动作没有对象名，按去掉助记符后的文字匹配；只触发原动作，不复制业务逻辑。
QAction *findAction(QMainWindow *window, const QString &text) {
    for (QAction *action : window->findChildren<QAction *>())
        if (plainText(action->text()) == text) return action;
    return nullptr;
}

QMenu *findMenu(QMainWindow *window, const QString &text) {
    if (auto *bar = qobject_cast<QMenuBar *>(window->menuWidget()))
        for (QAction *action : bar->actions())
            if (action->menu() && plainText(action->text()) == text) return action->menu();
    return nullptr;
}

QToolButton *railButton(QWidget *parent, const QString &name, const QString &tip) {
    auto *button = new QToolButton(parent);
    button->setObjectName(name);
    button->setToolTip(tip);
    button->setAutoRaise(true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setFixedSize(40, 40);
    button->setIconSize(QSize(18, 18));
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

QIcon plainStateIcon(const QIcon &icon);

// ---------- 3.7.6 服务器竖栏：右键菜单 + 悬停 × ----------
// 线条图标（与效果图同一套路径），按主题色即时生成
const char *const RailIconRefresh = "<path d='M19.5 12a7.5 7.5 0 1 1-2.2-5.3M19.5 4.5v4h-4'/>";
const char *const RailIconUnplug = "<path d='M9 3v5M15 3v5M6.5 8h11v3a5.5 5.5 0 0 1-11 0zM12 16.5v4M4 4l16 16'/>";
const char *const RailIconClose = "<path d='M7 7l10 10M17 7L7 17'/>";
const char *const RailIconBookmark = "<path d='M6.5 3.5h11v17L12 16.5l-5.5 4zM12 7.5v5M9.5 10h5'/>";
const char *const RailIconExit = "<path d='M14 4h4a2 2 0 0 1 2 2v12a2 2 0 0 1-2 2h-4M10 16l-4-4 4-4M6 12h10'/>";

QPixmap lineIcon(const char *paths, const QColor &color, int size, qreal ratio, qreal stroke = 1.8) {
    const QString svg = QStringLiteral("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='%1' stroke-width='%2' stroke-linecap='round' stroke-linejoin='round'>%3</svg>")
        .arg(color.name()).arg(stroke).arg(QLatin1String(paths));
    QSvgRenderer renderer(svg.toUtf8());
    QPixmap pixmap(QSize(size, size) * ratio);
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    renderer.render(&painter, QRectF(0, 0, size, size));
    return pixmap;
}

// 竖栏里的服务器头像按钮：悬停时右上角出现 ×（点击即断开/移除），意外掉线时右下角加断开角标，右键弹出管理菜单
class RailServerButton final : public QToolButton {
public:
    explicit RailServerButton(QWidget *parent) : QToolButton(parent) { setMouseTracking(true); }
    bool lost = false;       // 意外掉线（头像已在外部换成灰色）
    bool closable = false;   // 悬停时是否显示 ×
    std::function<void()> onClose;
    std::function<void(const QPoint &)> onMenu;
protected:
    void paintEvent(QPaintEvent *event) override {
        QToolButton::paintEvent(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const ThemeColors &c = themeColors();
        const qreal ratio = devicePixelRatioF();
        if (lost) {
            const QRectF badge(width() - 16, height() - 16, 15, 15);
            painter.setPen(QPen(c.frame, 2)); painter.setBrush(c.surface2); painter.drawEllipse(badge);
            painter.drawPixmap(badge.adjusted(3, 3, -3, -3).toRect(), lineIcon(RailIconUnplug, c.muted, 9, ratio, 2.4));
        }
        if (closable && underMouse()) {
            const QRectF box = closeRect();
            const bool over = box.contains(lastPos);
            painter.setPen(QPen(over ? c.danger : c.border, 1)); painter.setBrush(over ? c.danger : c.surface2); painter.drawEllipse(box.adjusted(0.5, 0.5, -0.5, -0.5));
            painter.drawPixmap(box.adjusted(3, 3, -3, -3).toRect(), lineIcon(RailIconClose, over ? QColor(Qt::white) : c.text, 9, ratio, 2.6));
        }
    }
    void mouseMoveEvent(QMouseEvent *event) override { lastPos = event->pos(); update(); QToolButton::mouseMoveEvent(event); }
    void enterEvent(QEvent *event) override { update(); QToolButton::enterEvent(event); }
    void leaveEvent(QEvent *event) override { update(); QToolButton::leaveEvent(event); }
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton && closable && closeRect().contains(event->pos())) { closePressed = true; event->accept(); return; }
        QToolButton::mousePressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (closePressed) {
            closePressed = false; event->accept();
            if (closeRect().contains(event->pos()) && onClose) { const auto action = onClose; QTimer::singleShot(0, this, action); }
            return;
        }
        QToolButton::mouseReleaseEvent(event);
    }
    void contextMenuEvent(QContextMenuEvent *event) override { if (onMenu) onMenu(event->globalPos()); event->accept(); }
private:
    bool closePressed = false;
    QPoint lastPos{-1, -1};
    QRectF closeRect() const { return QRectF(width() - 16, 0, 16, 16); }
};

// ---------- 3.7.7 竖栏书签面板（方案 E）：搜索 / 文件夹标签 / 两列卡片，单击即连接 ----------
class BookmarkTile final : public QAbstractButton {
public:
    BookmarkTile(QWidget *parent, const BookmarkNode &node) : QAbstractButton(parent), node(node) {
        setObjectName(QStringLiteral("MacLightBookmarkTile"));
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setFocusPolicy(Qt::NoFocus);
        setFixedHeight(52);
        setMinimumWidth(140);
        setMouseTracking(true);
        setToolTip(node.address.isEmpty() ? node.name : node.name + QLatin1Char('\n') + node.address);
    }
    QSize sizeHint() const override { return QSize(150, 52); }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const ThemeColors &c = themeColors();
        const bool hover = underMouse();
        const QRectF box = QRectF(rect()).adjusted(3, 3, -3, -3);
        if (hover) {   // 悬停发光：强调色外圈
            QColor glow = c.accent; glow.setAlpha(60);
            painter.setPen(QPen(glow, 4)); painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(box.adjusted(-1, -1, 1, 1), 11, 11);
        }
        painter.setPen(QPen(hover ? c.accent : c.border, 1));
        painter.setBrush(hover ? c.hover : c.surface2);
        painter.drawRoundedRect(box, 10, 10);
        const int side = 28;
        const QRect badgeRect(int(box.left()) + 9, int(box.center().y()) - side / 2, side, side);
        painter.drawPixmap(badgeRect, bookmarkBadge(node.name, side, devicePixelRatioF(), font()));
        const int left = badgeRect.right() + 9, right = int(box.right()) - 8;
        QFont title = font(); title.setPixelSize(12);
        painter.setFont(title); painter.setPen(c.text);
        painter.drawText(QRect(left, int(box.top()) + 6, right - left, 18), Qt::AlignVCenter | Qt::AlignLeft, QFontMetrics(title).elidedText(node.name, Qt::ElideRight, right - left));
        const int state = bookmarkState(node.id);
        QFont small = font(); small.setPixelSize(10);
        painter.setFont(small);
        if (hover) {
            // 3.7.8：悬停时下半行分成“连接 | 新标签”两半（已连接时左半为“切换”）
            const QPoint at = mapFromGlobal(QCursor::pos());
            for (int i = 0; i < 2; ++i) {
                const QRect half = i ? newTabHalf() : connectHalf();
                const bool over = half.contains(at);
                const QColor fill = i ? (over ? c.accent.lighter(118) : c.accent) : (over ? c.border.lighter(140) : c.border);
                painter.setPen(Qt::NoPen); painter.setBrush(fill);
                painter.drawRoundedRect(QRectF(half), 5, 5);
                painter.setPen(i ? QColor(Qt::white) : c.text2);
                painter.drawText(half, Qt::AlignCenter, i ? QStringLiteral("新标签") : (state == 1 ? QStringLiteral("切换") : QStringLiteral("连接")));
            }
        } else {
            const QString sub = state == 1 ? QStringLiteral("● 已连接") : state == 2 ? QStringLiteral("连接已丢失") : node.address;
            painter.setPen(state == 1 ? c.talk : state == 2 ? c.warn : c.faint);
            painter.drawText(QRect(left, int(box.top()) + 24, right - left, 16), Qt::AlignVCenter | Qt::AlignLeft, QFontMetrics(small).elidedText(sub, Qt::ElideRight, right - left));
        }
    }
    void enterEvent(QEvent *event) override { update(); QAbstractButton::enterEvent(event); }
    void leaveEvent(QEvent *event) override { update(); QAbstractButton::leaveEvent(event); }
    void mouseMoveEvent(QMouseEvent *event) override { update(); event->accept(); }
    void mousePressEvent(QMouseEvent *event) override { event->accept(); }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (!rect().contains(event->pos())) return;
        if (event->button() == Qt::RightButton) { if (onContext) onContext(event->globalPos()); return; }
        if (event->button() == Qt::MiddleButton) { if (onOpen) onOpen(true); return; }
        if (event->button() == Qt::LeftButton && onOpen) onOpen(newTabHalf().contains(event->pos()));
    }
    bool hitButton(const QPoint &pos) const override { return rect().contains(pos); }
public:
    BookmarkNode node;
    std::function<void(bool newTab)> onOpen;
    std::function<void(const QPoint &)> onContext;
private:
    QRect subRow() const {
        const QRectF box = QRectF(rect()).adjusted(3, 3, -3, -3);
        const int left = int(box.left()) + 9 + 28 + 9, right = int(box.right()) - 8;
        return QRect(left, int(box.top()) + 25, right - left, 17);
    }
    QRect connectHalf() const { const QRect r = subRow(); return QRect(r.left(), r.top(), (r.width() - 4) / 2, r.height()); }
    QRect newTabHalf() const { const QRect r = subRow(); const int w = (r.width() - 4) / 2; return QRect(r.right() - w + 1, r.top(), w, r.height()); }
};

class BookmarkPopover final : public QWidget {
public:
    explicit BookmarkPopover(QWidget *parent) : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint) {
        setObjectName(QStringLiteral("MacLightBookmarkPopover"));
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_DeleteOnClose, true);
        setFixedWidth(356);
        const ThemeColors &c = themeColors();
        setStyleSheet(QStringLiteral(
            "QLineEdit#MacLightPopoverSearch{background:%1;border:1px solid %2;border-radius:8px;padding:5px 10px;color:%3;font-size:12px;}"
            "QLineEdit#MacLightPopoverSearch:focus{border-color:%4;}"
            "QPushButton#MacLightPopoverChip{background:%1;color:%5;border:none;border-radius:11px;padding:3px 11px;font-size:11px;}"
            "QPushButton#MacLightPopoverChip:checked{background:%6;color:%3;}"
            "QPushButton#MacLightPopoverAction{background:%1;color:%7;border:1px solid %2;border-radius:8px;padding:6px 10px;font-size:12px;}"
            "QPushButton#MacLightPopoverAction:hover{background:%8;color:%3;}"
            "QLabel#MacLightPopoverEmpty{color:%5;font-size:12px;padding:18px 0;}"
            "QScrollArea,QWidget#MacLightPopoverCards{background:transparent;border:none;}")
            .arg(c.surface2.name(), c.border.name(), c.text.name(), c.accent.name(), c.muted.name(), mix(c.accent, c.surface, 0.30).name(), c.text2.name(), c.hover.name()));
        auto *column = new QVBoxLayout(this);
        column->setContentsMargins(14, 14, 14, 14);
        column->setSpacing(10);
        search = new QLineEdit(this);
        search->setObjectName(QStringLiteral("MacLightPopoverSearch"));
        search->setPlaceholderText(QStringLiteral("搜索书签或输入地址直接连接"));
        search->setClearButtonEnabled(true);
        column->addWidget(search);
        chips = new QHBoxLayout; chips->setSpacing(6);
        column->addLayout(chips);
        auto *scroll = new QScrollArea(this);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        cards = new QWidget(scroll);
        cards->setObjectName(QStringLiteral("MacLightPopoverCards"));
        grid = new QGridLayout(cards);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(4);
        scroll->setWidget(cards);
        column->addWidget(scroll, 1);
        this->scroll = scroll;
        auto *footer = new QHBoxLayout; footer->setSpacing(8);
        auto *add = new QPushButton(QStringLiteral("加入当前服务器"), this);
        auto *manage = new QPushButton(QStringLiteral("管理书签…"), this);
        for (QPushButton *b : {add, manage}) { b->setObjectName(QStringLiteral("MacLightPopoverAction")); b->setCursor(Qt::PointingHandCursor); b->setFocusPolicy(Qt::NoFocus); footer->addWidget(b, 1); }
        add->setIcon(QIcon(lineIcon("<path d='M6.5 3.5h11v17L12 16.5l-5.5 4zM12 7.5v5M9.5 10h5'/>", c.text2, 14, devicePixelRatioF())));
        manage->setIcon(QIcon(lineIcon("<rect x='4' y='4' width='7' height='7' rx='1.5'/><rect x='13' y='4' width='7' height='7' rx='1.5'/><rect x='4' y='13' width='7' height='7' rx='1.5'/><rect x='13' y='13' width='7' height='7' rx='1.5'/>", c.text2, 14, devicePixelRatioF())));
        column->addLayout(footer);
        QObject::connect(add, &QPushButton::clicked, this, [this] { runMenuAction(QStringLiteral("添加到书签")); });
        QObject::connect(manage, &QPushButton::clicked, this, [this] { runMenuAction(QStringLiteral("管理书签")); });
        QObject::connect(search, &QLineEdit::textChanged, this, [this] { rebuild(); });
        QObject::connect(search, &QLineEdit::returnPressed, this, [this] { submit(); });
        all = currentBookmarks();
        // 文件夹标签：全部 + 顶层文件夹
        addChip(QStringLiteral("全部"), -1);
        for (int i = 0; i < all.size(); ++i) if (all[i].folder) addChip(all[i].name, i);
        chips->addStretch(1);
        rebuild();
    }
    void popupNear(QWidget *anchor) {
        adjustSize();
        QPoint at = anchor->mapToGlobal(QPoint(anchor->width() + 8, -12));
        if (QScreen *screen = anchor->screen()) {
            const QRect area = screen->availableGeometry();
            at.setY(qBound(area.top() + 8, at.y(), area.bottom() - height() - 8));
        }
        move(at);
        show();
        search->setFocus(Qt::PopupFocusReason);
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const ThemeColors &c = themeColors();
        painter.setPen(QPen(c.border, 1));
        painter.setBrush(c.surface);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    }
private:
    QLineEdit *search = nullptr;
    QHBoxLayout *chips = nullptr;
    QWidget *cards = nullptr;
    QGridLayout *grid = nullptr;
    QScrollArea *scroll = nullptr;
    QVector<BookmarkNode> all;
    int folder = -1;
    QList<QPushButton *> chipButtons;

    static QColor mix(const QColor &a, const QColor &b, qreal t) {
        return QColor::fromRgbF(a.redF() * t + b.redF() * (1 - t), a.greenF() * t + b.greenF() * (1 - t), a.blueF() * t + b.blueF() * (1 - t));
    }
    void addChip(const QString &text, int index) {
        auto *chip = new QPushButton(text, this);
        chip->setObjectName(QStringLiteral("MacLightPopoverChip"));
        chip->setCheckable(true);
        chip->setChecked(index == folder);
        chip->setCursor(Qt::PointingHandCursor);
        chip->setFocusPolicy(Qt::NoFocus);
        chips->addWidget(chip);
        chipButtons << chip;
        QObject::connect(chip, &QPushButton::clicked, this, [this, index, chip] {
            folder = index;
            for (QPushButton *b : chipButtons) b->setChecked(b == chip);
            rebuild();
        });
    }
    static void flatten(const QVector<BookmarkNode> &list, QVector<BookmarkNode> &out) {
        for (const BookmarkNode &node : list) { if (node.folder) flatten(node.children, out); else out << node; }
    }
    QVector<BookmarkNode> shown() const {
        QVector<BookmarkNode> source, result;
        if (folder >= 0 && folder < all.size()) flatten(all[folder].children, source); else flatten(all, source);
        const QString needle = search->text().trimmed();
        for (const BookmarkNode &node : source)
            if (needle.isEmpty() || node.name.contains(needle, Qt::CaseInsensitive) || node.address.contains(needle, Qt::CaseInsensitive)) result << node;
        return result;
    }
    void rebuild() {
        while (QLayoutItem *item = grid->takeAt(0)) { delete item->widget(); delete item; }
        const QVector<BookmarkNode> list = shown();
        for (int i = 0; i < list.size(); ++i) {
            auto *tile = new BookmarkTile(cards, list[i]);
            const QString id = list[i].id;
            // 左键：已连接则切换，否则当前标签页连接；“新标签”半边或中键：在新标签页连接；右键：书签菜单
            tile->onOpen = [this, id](bool newTab) { close(); QTimer::singleShot(0, qApp, [id, newTab] { if (newTab) connectBookmark(id, true); else openBookmark(id); }); };
            const QPointer<QWidget> self(this);
            tile->onContext = [self, id](const QPoint &at) { execBookmarkMenu(id, at, [self] { if (self) self->close(); }); };
            grid->addWidget(tile, i / 2, i % 2);
        }
        if (list.isEmpty()) {
            auto *empty = new QLabel(search->text().trimmed().isEmpty() ? QStringLiteral("还没有书签") : QStringLiteral("没有匹配的书签，按回车按地址连接"), cards);
            empty->setObjectName(QStringLiteral("MacLightPopoverEmpty"));
            empty->setAlignment(Qt::AlignCenter);
            grid->addWidget(empty, 0, 0, 1, 2);
        }
        grid->setRowStretch(grid->rowCount(), 1);
        const int rows = qMax(1, (list.size() + 1) / 2);
        scroll->setFixedHeight(qMin(4, rows) * 56 + 4);
        adjustSize();
    }
    void submit() {
        const QVector<BookmarkNode> list = shown();
        const QString text = search->text().trimmed();
        close();
        if (list.size() == 1) { const QString id = list.first().id; QTimer::singleShot(0, qApp, [id] { openBookmark(id); }); }
        else if (list.isEmpty() && !text.isEmpty()) QTimer::singleShot(0, qApp, [text] { connectAddress(text); });
    }
    void runMenuAction(const QString &prefix) {
        close();
        QMenu *menu = nativeBookmarksMenu();
        if (!menu) return;
        for (QAction *action : menu->actions())
            if (!action->menu() && !action->isSeparator() && action->data().toString().isEmpty() && plainText(action->text()).startsWith(prefix)) { QTimer::singleShot(0, action, &QAction::trigger); return; }
    }
};
// 左侧服务器竖栏：镜像原服务器标签，点选即切换原标签；附加连接、书签、联系人与选项入口。
class ServerRail final : public QWidget {
public:
    ServerRail(QMainWindow *window, QTabWidget *servers, const WorkspaceIconProvider &icons)
        : QWidget(nullptr), window(window), servers(servers), icons(icons) {
        setObjectName(QLatin1String(RailName));
        setAttribute(Qt::WA_StyledBackground, true);
        setFixedWidth(64);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(12, 12, 12, 12);
        layout->setSpacing(10);
        tabs = new QVBoxLayout;
        tabs->setSpacing(10);
        layout->addLayout(tabs);
        auto *line = new QWidget(this);
        line->setObjectName(QStringLiteral("MacLightRailSeparator"));
        line->setAttribute(Qt::WA_StyledBackground, true);
        line->setFixedSize(24, 1);
        layout->addWidget(line, 0, Qt::AlignHCenter);
        add = railButton(this, QStringLiteral("MacLightRailAdd"), QStringLiteral("连接服务器"));
        bookmarks = railButton(this, QStringLiteral("MacLightRailBookmarks"), QStringLiteral("书签"));
        layout->addWidget(add);
        layout->addWidget(bookmarks);
        layout->addStretch(1);
        // 3.7.10 个人定制：齿轮上方的按键通话 / 语音感应切换按钮，与齿轮之间多留一点间距避免误点
        layout->addWidget(createVoiceModeRailButton(this), 0, Qt::AlignHCenter);
        layout->addSpacing(4);
        options = railButton(this, QStringLiteral("MacLightRailTool"), QStringLiteral("选项"));
        layout->addWidget(options);
        QObject::connect(add, &QToolButton::clicked, this, [this] { trigger(QStringLiteral("连接")); });
        QObject::connect(options, &QToolButton::clicked, this, [this] { trigger(QStringLiteral("选项")); });
        // 书签按钮：弹出书签面板（方案 E）
        QObject::connect(bookmarks, &QToolButton::clicked, this, [this] {
            if (popover) { popover->close(); return; }
            auto *panel = new BookmarkPopover(this);
            popover = panel;
            panel->popupNear(bookmarks);
        });
        QObject::connect(servers, &QTabWidget::currentChanged, this, [this] { refresh(); });
        // 横幅下载完成或更换后需要更新图标，低频检查即可
        auto *poll = new QTimer(this);
        poll->setInterval(1500);
        QObject::connect(poll, &QTimer::timeout, this, [this] { refresh(); });
        poll->start();
        refreshIcons();
    }
    void refreshIcons() {
        add->setIcon(icons(QStringLiteral("ADD")));
        bookmarks->setIcon(icons(QStringLiteral("BOOKMARK_MANAGER")));
        options->setIcon(icons(QStringLiteral("SETTINGS")));
    }
    void refresh() {
        if (!servers) return;
        // 原标签栏由竖栏替代显示；原标签对象、顺序及右键菜单保持在原控件中
        if (servers->tabBar()->isVisible()) servers->tabBar()->hide();
        hookDisconnectActions();
        QStringList titles;
        for (int i = 0; i < servers->count(); ++i) titles << servers->tabText(i);
        const int current = servers->currentIndex();
        // 每个标签的连接状态：c 已连接 / l 意外掉线 / n 未连接（含主动断开、尚未连接）
        QStringList states;
        QSet<QWidget *> alive;
        for (int i = 0; i < servers->count(); ++i) {
            QWidget *view = servers->widget(i);
            alive.insert(view);
            const bool connected = isConnected(i);
            // 刚连上：认领书签连接并记入“最近连接”；之后不再隐藏（退出后又在此标签连接的情况）
            if (connected && !connectedNow.contains(view)) { connectedNow.insert(view); exited.remove(view); noteViewConnected(view, plainTitle(i)); }
            if (!connected) connectedNow.remove(view);
            // 断开是异步的：正在断开的标签在频道树清空前仍显示为已连接，此时不能清掉“主动断开”标记
            if (connected) { everConnected.insert(view); if (!disconnecting.contains(view)) manual.remove(view); }
            else disconnecting.remove(view);
            // 主动重连：断开完成后调用原视图的自动重连
            if (!connected && pendingReconnect.contains(view)) { pendingReconnect.remove(view); invokeReconnect(view); }
            // c 已连接 / l 意外掉线 / d 主动断开（保留灰色）/ x 已退出（隐藏）/ n 未连接
            const QString state = connected ? QStringLiteral("c") : exited.contains(view) ? QStringLiteral("x") : isLost(view) ? QStringLiteral("l")
                : everConnected.contains(view) ? QStringLiteral("d") : QStringLiteral("n");
            states << state;
            // 供书签菜单/书签面板判断“已连接 / 连接已丢失”
            view->setProperty("maclightRailState", state == QLatin1String("c") ? QStringLiteral("connected") : state == QLatin1String("l") ? QStringLiteral("lost") : QStringLiteral("idle"));
        }
        // 已关闭标签的记录一并清掉
        const auto prune = [&alive](QSet<QWidget *> &set) { for (auto it = set.begin(); it != set.end();) it = alive.contains(*it) ? std::next(it) : set.erase(it); };
        prune(everConnected); prune(manual); prune(pendingReconnect); prune(closeQueue); prune(disconnecting); prune(exited); prune(connectedNow);
        sweepClosed();
        // 每个服务器的横幅来源（动图只按来源判断，不随帧变化重建）
        QStringList sources;
        for (int i = 0; i < servers->count(); ++i) {
            QLabel *banner = bannerFor(i);
            const QPixmap frame = bannerPixmap(banner);
            sources << (frame.isNull() ? QString() : QStringLiteral("%1|%2|%3").arg(reinterpret_cast<quintptr>(banner)).arg(reinterpret_cast<quintptr>(banner->movie())).arg(banner->movie() ? banner->movie()->fileName() : QString::number(frame.cacheKey())));
        }
        if (titles == lastTitles && current == lastCurrent && sources == lastSources && states == lastStates && themeRevision() == lastTheme) return;
        lastTitles = titles; lastCurrent = current; lastSources = sources; lastStates = states; lastTheme = themeRevision();
        while (QLayoutItem *item = tabs->takeAt(0)) { delete item->widget(); delete item; }
        for (int i = 0; i < titles.size(); ++i) {
            QString title = titles[i]; title.remove(QLatin1Char('&'));
            const QString state = states[i];
            if (state == QLatin1String("x")) continue;   // 已退出的最后一个标签不显示
            auto *button = new RailServerButton(this);
            button->setObjectName(QStringLiteral("MacLightRailServer"));
            button->setAutoRaise(true);
            button->setFocusPolicy(Qt::NoFocus);
            button->setFixedSize(40, 40);
            button->setCursor(Qt::PointingHandCursor);
            button->setCheckable(true);
            button->setChecked(i == current);
            button->setIconSize(QSize(36, 36));
            QPixmap face = serverIcon(title, bannerPixmap(bannerFor(i)));
            if (state == QLatin1String("l") || state == QLatin1String("d")) face = dimmed(face);
            button->setIcon(plainStateIcon(QIcon(face)));   // 选中时不套用系统着色
            button->setToolButtonStyle(Qt::ToolButtonIconOnly);
            button->lost = state == QLatin1String("l") || state == QLatin1String("d");
            // 已连接、掉线或还有其他标签时才显示 ×（最后一个未连接的标签无可断开/移除）
            button->closable = state != QLatin1String("n") || titles.size() > 1;
            button->setToolTip(state == QLatin1String("l") ? title + QStringLiteral("（连接已丢失）\n右键可重新连接或退出")
                : state == QLatin1String("d") ? title + QStringLiteral("（已断开）\n右键可重新连接或退出")
                : state == QLatin1String("c") ? title + QStringLiteral("\n点 × 退出此服务器，右键查看更多") : title);
            QWidget *view = servers->widget(i);
            const QPointer<QWidget> guarded(view);
            QObject::connect(button, &QToolButton::clicked, this, [this, guarded] { if (servers && guarded) servers->setCurrentWidget(guarded); refresh(); });
            button->onClose = [this, guarded] { if (guarded) exitView(guarded); };
            button->onMenu = [this, guarded](const QPoint &at) { if (guarded) showMenu(guarded, at); };
            tabs->addWidget(button);
        }
    }
private:
    QPointer<QMainWindow> window;
    QPointer<QTabWidget> servers;
    WorkspaceIconProvider icons;
    QVBoxLayout *tabs = nullptr;
    QToolButton *add = nullptr, *bookmarks = nullptr, *options = nullptr;
    QStringList lastTitles;
    QStringList lastSources;
    QStringList lastStates;
    quint64 lastTheme = 0;
    int lastCurrent = -2;
    QSet<QWidget *> everConnected;     // 曾经连上过的标签
    QSet<QWidget *> manual;            // 主动断开（不显示为掉线）
    QSet<QWidget *> pendingReconnect;  // 断开完成后要重新连接
    QSet<QWidget *> closeQueue;        // 断开完成后要关闭的标签
    QSet<QWidget *> disconnecting;     // 已发出断开、频道树尚未清空
    QSet<QWidget *> exited;            // 已退出的最后一个标签（隐藏，直到在其中重新连接）
    QSet<QWidget *> connectedNow;      // 当前已连接（用于发现“刚连上”）
    QPointer<QWidget> popover;         // 书签面板
    QList<QPointer<QAction>> hooked;
    QPointer<QLabel> toast;

    bool isConnected(int index) const {
        QWidget *view = servers ? servers->widget(index) : nullptr;
        auto *tree = view ? view->findChild<QTreeView *>(QStringLiteral("ServerTreeView")) : nullptr;
        return tree && tree->model() && tree->model()->rowCount() > 0;
    }
    bool isLost(QWidget *view) const { return everConnected.contains(view) && !manual.contains(view) && !pendingReconnect.contains(view); }
    static QPixmap dimmed(const QPixmap &source) {
        QImage gray = source.toImage().convertToFormat(QImage::Format_ARGB32);
        for (int y = 0; y < gray.height(); ++y) {
            auto *line = reinterpret_cast<QRgb *>(gray.scanLine(y));
            for (int x = 0; x < gray.width(); ++x) { const int v = qGray(line[x]); line[x] = qRgba(v, v, v, qAlpha(line[x]) * 45 / 100); }
        }
        QPixmap output = QPixmap::fromImage(gray);
        output.setDevicePixelRatio(source.devicePixelRatio());
        return output;
    }
    // 原“连接”菜单里的断开动作：单个断开 / 断开所有服务器
    QAction *disconnectAction(bool all) const {
        if (!window) return nullptr;
        QMenu *menu = findMenu(window, QStringLiteral("连接"));
        if (!menu) return nullptr;
        for (QAction *action : menu->actions()) {
            const QString text = plainText(action->text());
            if (text.startsWith(QStringLiteral("断开")) && text.contains(QStringLiteral("所有")) == all) return action;
        }
        return nullptr;
    }
    // 通过原菜单主动断开的标签：不显示为掉线，保留灰色头像（与右键“断开连接”一致）
    void hookDisconnectActions() {
        for (bool all : {false, true}) {
            QAction *action = disconnectAction(all);
            if (!action || action->property("maclightRailHooked").toBool()) continue;
            action->setProperty("maclightRailHooked", true);
            QObject::connect(action, &QAction::triggered, this, [this, all] {
                if (!servers || suppressHook) return;
                if (all) { for (int i = 0; i < servers->count(); ++i) { manual.insert(servers->widget(i)); markDisconnecting(servers->widget(i)); } }
                else if (QWidget *view = servers->currentWidget()) { manual.insert(view); markDisconnecting(view); }
                QTimer::singleShot(300, this, [this] { refresh(); });
            });
        }
    }
    bool suppressHook = false;
    // 记为“正在断开”；10 秒内仍未断开（如断开失败）则放弃该标记
    void markDisconnecting(QWidget *view) {
        disconnecting.insert(view);
        const QPointer<QWidget> guarded(view);
        QTimer::singleShot(10000, this, [this, guarded] { if (guarded) disconnecting.remove(guarded); });
    }
    // 在指定标签上执行原断开动作（原动作只作用于当前标签，执行后切回原来的标签）
    void runDisconnect(QWidget *view) {
        QAction *action = disconnectAction(false);
        if (!servers || !action) return;
        markDisconnecting(view);
        QWidget *previous = servers->currentWidget();
        servers->setCurrentWidget(view);
        suppressHook = true; action->trigger(); suppressHook = false;
        if (previous && previous != view && servers->indexOf(previous) >= 0) servers->setCurrentWidget(previous);
    }
    void closeView(QWidget *view) {
        if (!servers || servers->count() <= 1 || servers->indexOf(view) < 0) return;
        // 原标签管理器关闭标签按钮所用的槽（参数为该标签的服务器视图），由原程序负责释放连接与视图
        QMetaObject::invokeMethod(servers, "onCloseTabButton", Qt::DirectConnection, Q_ARG(QWidget *, view));
    }
    // 断开完成（频道树已清空）的待关闭标签依次关闭；始终保留最后一个标签
    void sweepClosed() {
        if (!servers) return;
        for (QWidget *view : closeQueue.values()) {
            const int index = servers->indexOf(view);
            if (index < 0) { closeQueue.remove(view); continue; }
            if (isConnected(index)) continue;
            if (servers->count() <= 1) { closeQueue.remove(view); continue; }
            closeQueue.remove(view);
            closeView(view);
        }
    }
    // 断开连接：只断开，保留灰色头像（可右键重新连接或退出）
    void disconnectView(QWidget *view, bool notify) {
        if (!servers) return;
        const int index = servers->indexOf(view);
        if (index < 0) return;
        const QString title = plainTitle(index);
        manual.insert(view);
        pendingReconnect.remove(view);
        closeQueue.remove(view);
        if (isConnected(index)) runDisconnect(view);
        if (notify) showToast(QStringLiteral("已断开“%1”，可右键重新连接").arg(title));
        QTimer::singleShot(0, this, [this] { refresh(); });
        QTimer::singleShot(400, this, [this] { refresh(); });
        QTimer::singleShot(1200, this, [this] { refresh(); });
    }
    // 退出此服务器（右键“退出”与悬停 ×）：断开并移除头像，不保留灰色；最后一个标签无法关闭，改为隐藏
    void exitView(QWidget *view) {
        if (!servers) return;
        const int index = servers->indexOf(view);
        if (index < 0) return;
        const QString title = plainTitle(index);
        manual.insert(view);
        pendingReconnect.remove(view);
        if (servers->count() > 1) closeQueue.insert(view); else exited.insert(view);
        if (isConnected(index)) runDisconnect(view);
        // 退出当前服务器时切到竖栏里的下一个服务器
        if (servers->currentWidget() == view && servers->count() > 1) servers->setCurrentIndex(index + 1 < servers->count() ? index + 1 : index - 1);
        showToast(QStringLiteral("已退出“%1”").arg(title));
        QTimer::singleShot(0, this, [this] { refresh(); });
        QTimer::singleShot(400, this, [this] { refresh(); });
        QTimer::singleShot(1200, this, [this] { refresh(); });
    }
    void disconnectOthers(QWidget *keep) {
        if (!servers) return;
        QList<QWidget *> others;
        for (int i = 0; i < servers->count(); ++i) if (servers->widget(i) != keep && isConnected(i)) others << servers->widget(i);
        for (QWidget *view : others) disconnectView(view, false);
        servers->setCurrentWidget(keep);
        showToast(QStringLiteral("已断开其他服务器"));
    }
    // 添加到书签：切到该服务器后触发原“书签 → 添加到书签”
    void addBookmark(QWidget *view) {
        if (!servers || servers->indexOf(view) < 0) return;
        servers->setCurrentWidget(view);
        QMenu *menu = nativeBookmarksMenu();
        if (!menu) return;
        for (QAction *action : menu->actions())
            if (!action->menu() && !action->isSeparator() && action->data().toString().isEmpty() && plainText(action->text()).startsWith(QStringLiteral("添加到书签"))) { action->trigger(); return; }
    }    void invokeReconnect(QWidget *view) {
        // 原服务器视图自带的自动重连槽，沿用原连接参数
        QList<QObject *> candidates{view};
        for (QObject *child : view->findChildren<QObject *>()) candidates << child;
        for (QObject *object : candidates)
            if (object->metaObject()->indexOfMethod("onAutoreconnect()") >= 0) { QMetaObject::invokeMethod(object, "onAutoreconnect", Qt::QueuedConnection); return; }
    }
    void reconnectView(QWidget *view) {
        if (!servers) return;
        const int index = servers->indexOf(view);
        if (index < 0) return;
        closeQueue.remove(view);
        if (isConnected(index)) {
            // 已连接：先断开，频道树清空后再重连（期间不显示为掉线）
            manual.insert(view);
            pendingReconnect.insert(view);
            runDisconnect(view);
            QTimer::singleShot(400, this, [this] { refresh(); });
        } else {
            manual.remove(view);
            invokeReconnect(view);
        }
        servers->setCurrentWidget(view);
        QTimer::singleShot(0, this, [this] { refresh(); });
    }
    QString plainTitle(int index) const { QString title = servers->tabText(index); title.remove(QLatin1Char('&')); return title; }
    // 右键菜单（08b）：添加到书签、重新连接、断开连接｜断开其他服务器、退出此服务器
    void showMenu(QWidget *view, const QPoint &at) {
        if (!servers) return;
        const int index = servers->indexOf(view);
        if (index < 0) return;
        const bool connected = isConnected(index);
        const bool lost = !connected && isLost(view);
        const bool wasConnected = !connected && everConnected.contains(view);
        bool others = false;
        for (int i = 0; i < servers->count(); ++i) if (i != index && isConnected(i)) others = true;
        const ThemeColors &c = themeColors();
        const qreal ratio = devicePixelRatioF();
        auto *menu = new QMenu(this);
        menu->setObjectName(QStringLiteral("MacLightRailMenu"));
        menu->setAttribute(Qt::WA_DeleteOnClose);
        // 标题行
        auto *header = new QWidget(menu);
        header->setObjectName(QStringLiteral("MacLightRailMenuHeader"));
        auto *row = new QHBoxLayout(header);
        row->setContentsMargins(10, 6, 10, 6); row->setSpacing(8);
        auto *face = new QLabel(header);
        QPixmap small = serverIcon(plainTitle(index), bannerPixmap(bannerFor(index))).scaled(QSize(20, 20) * ratio, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        small.setDevicePixelRatio(ratio);
        face->setPixmap(connected ? small : dimmed(small));
        auto *name = new QLabel(plainTitle(index), header);
        name->setObjectName(QStringLiteral("MacLightRailMenuTitle"));
        auto *status = new QLabel(connected ? QStringLiteral("● 已连接") : lost ? QStringLiteral("连接已丢失") : wasConnected ? QStringLiteral("已断开") : QStringLiteral("未连接"), header);
        status->setObjectName(QStringLiteral("MacLightRailMenuStatus"));
        status->setStyleSheet(QStringLiteral("color:%1;").arg((connected ? c.talk : lost ? c.warn : c.faint).name()));
        row->addWidget(face); row->addWidget(name); row->addStretch(1); row->addSpacing(14); row->addWidget(status);
        auto *headerAction = new QWidgetAction(menu);
        headerAction->setDefaultWidget(header);
        menu->addAction(headerAction);
        menu->addSeparator();
        const QPointer<QWidget> guarded(view);
        const auto item = [&](const char *icon, const QString &text, bool danger, bool enabled, std::function<void()> run) {
            auto *button = new QPushButton(text, menu);
            button->setObjectName(QStringLiteral("MacLightRailMenuRow"));
            button->setProperty("maclightDanger", danger);
            button->setFlat(true);
            button->setEnabled(enabled);
            button->setCursor(enabled ? Qt::PointingHandCursor : Qt::ArrowCursor);
            button->setFocusPolicy(Qt::NoFocus);
            button->setIcon(QIcon(lineIcon(icon, danger ? c.danger : enabled ? c.text2 : c.faint, 15, ratio)));
            button->setIconSize(QSize(15, 15));
            auto *action = new QWidgetAction(menu);
            action->setDefaultWidget(button);
            menu->addAction(action);
            QObject::connect(button, &QPushButton::clicked, menu, [menu, run] { menu->close(); QTimer::singleShot(0, run); });
        };
        if (connected || wasConnected) {
            const bool saved = !bookmarkForView(view, plainTitle(index)).isEmpty();
            item(RailIconBookmark, saved ? QStringLiteral("已在书签中") : QStringLiteral("添加到书签"), false, !saved, [this, guarded] { if (guarded) addBookmark(guarded); });
            item(RailIconRefresh, QStringLiteral("重新连接"), false, true, [this, guarded] { if (guarded) reconnectView(guarded); });
            if (connected) item(RailIconUnplug, QStringLiteral("断开连接"), false, true, [this, guarded] { if (guarded) disconnectView(guarded, true); });
            menu->addSeparator();
        }
        if (connected && others) item(RailIconUnplug, QStringLiteral("断开其他服务器"), false, true, [this, guarded] { if (guarded) disconnectOthers(guarded); });
        item(RailIconExit, QStringLiteral("退出此服务器"), true, true, [this, guarded] { if (guarded) exitView(guarded); });
        menu->popup(at);
    }    void showToast(const QString &text) {
        if (!window || !servers) return;
        if (!toast) {
            toast = new QLabel(window);
            toast->setObjectName(QStringLiteral("MacLightRailToast"));
            toast->setAttribute(Qt::WA_TransparentForMouseEvents);
        }
        const ThemeColors &c = themeColors();
        toast->setStyleSheet(QStringLiteral("QLabel{background:%1;color:%2;border:1px solid %3;border-radius:8px;padding:7px 14px;font-size:12px;}")
            .arg(c.surface2.name(), c.text2.name(), c.border.name()));
        toast->setText(text);
        toast->adjustSize();
        QWidget *area = servers->parentWidget() ? servers->parentWidget() : servers.data();
        const QPoint origin = area->mapTo(window, QPoint(0, 0));
        toast->move(origin.x() + (area->width() - toast->width()) / 2, origin.y() + area->height() - toast->height() - 90);
        toast->raise();
        toast->show();
        const QPointer<QLabel> shown(toast);
        const int serial = ++toastSerial;
        QTimer::singleShot(2500, this, [this, shown, serial] { if (shown && serial == toastSerial) shown->hide(); });
    }
    int toastSerial = 0;
    // 资料面板移入右栏后，原横幅随面板一起移动；通过服务器视图记录的面板找到它
    QLabel *bannerFor(int index) const {
        if (!servers) return nullptr;
        QWidget *view = servers->widget(index);
        if (!view) return nullptr;
        QWidget *pane = view->property("maclightInspectorPane").value<QWidget *>();
        for (QWidget *root : {pane, view}) {
            if (!root) continue;
            for (QLabel *label : root->findChildren<QLabel *>()) if (label->inherits("Banner")) return label;
        }
        return nullptr;
    }
    static QPixmap bannerPixmap(QLabel *banner) {
        if (!banner || banner->isHidden()) return QPixmap();
        if (QMovie *movie = banner->movie()) if (movie->isValid()) return movie->currentPixmap();
        if (const QPixmap *pixmap = banner->pixmap()) return *pixmap;
        return QPixmap();
    }
    // 服务器名缩写：中文取前两个字，英文取前两个单词首字母（单个单词取前两个字母），跳过符号与表情
    static QString abbreviation(const QString &title) {
        QStringList words;
        QString word;
        for (const QChar ch : title) {
            if (ch.isLetterOrNumber()) {
                if (ch.script() == QChar::Script_Han) { if (!word.isEmpty()) { words << word; word.clear(); } words << QString(ch); }
                else word += ch;
            } else if (!word.isEmpty()) { words << word; word.clear(); }
        }
        if (!word.isEmpty()) words << word;
        if (words.isEmpty()) return QStringLiteral("?");
        const bool han = words.first().size() == 1 && words.first().at(0).script() == QChar::Script_Han;
        if (han) return words.size() > 1 && words.at(1).at(0).script() == QChar::Script_Han ? words.at(0) + words.at(1) : words.at(0);
        if (words.size() > 1) return QString(words.at(0).at(0)).toUpper() + QString(words.at(1).at(0)).toUpper();
        return words.at(0).left(2).at(0).toUpper() + words.at(0).mid(1, 1);
    }
    // 有横幅时把横幅等比裁成圆角方块；没有时用按名字固定生成的颜色加两字缩写
    QPixmap serverIcon(const QString &title, const QPixmap &banner) const {
        const qreal ratio = devicePixelRatioF();
        const int side = 36;
        QPixmap output(QSize(side, side) * ratio);
        output.setDevicePixelRatio(ratio);
        output.fill(Qt::transparent);
        QPainter painter(&output);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        QPainterPath clip; clip.addRoundedRect(QRectF(0, 0, side, side), 10, 10);
        painter.setClipPath(clip);
        if (!banner.isNull()) {
            // 横幅通常是宽图：取以中心为准的正方形区域
            const QSizeF source = QSizeF(banner.size());
            const qreal crop = qMin(source.width(), source.height());
            painter.drawPixmap(QRectF(0, 0, side, side), banner, QRectF((source.width() - crop) / 2, (source.height() - crop) / 2, crop, crop));
        } else {
            painter.fillRect(QRectF(0, 0, side, side), avatarColorFor(title));
            const QString text = abbreviation(title);
            QFont font = this->font();
            font.setBold(true);
            font.setPixelSize(text.size() > 1 ? 13 : 16);
            painter.setFont(font);
            painter.setPen(Qt::white);
            painter.drawText(QRectF(0, 0, side, side), Qt::AlignCenter, text);
        }
        return output;
    }
    void trigger(const QString &text) {
        if (!window) return;
        if (QAction *action = findAction(window, text)) action->trigger();
    }
};

// 圆形头像：有原客户端已缓存的真实头像时显示照片，否则显示字母头像；发言时加发言色细环
class AvatarBadge final : public QWidget {
public:
    AvatarBadge(int diameter, QWidget *parent) : QWidget(parent), side(diameter) {
        setObjectName(QStringLiteral("MacLightAvatarBadge"));
        setFixedSize(side + 8, side + 8);
        setAttribute(Qt::WA_TranslucentBackground);
    }
    // 压在头图上时，头像外圈画一圈资料栏底色，与横幅分开
    void setBackdrop(bool value) { backdrop = value; update(); }
    void setSource(const QString &name, const QString &path, bool talking) {
        if (name == displayName && path == photoPath && talking == speaking && themeStamp == themeRevision()) return;
        if (path != photoPath) {
            photo = QImage();
            if (movie) { movie->stop(); movie->deleteLater(); movie = nullptr; }
            QImageReader reader(path);
            reader.setAutoTransform(true);
            const QSize native = path.isEmpty() ? QSize() : reader.size();
            if (native.isValid() && native.width() <= 4096 && native.height() <= 4096) {
                if (reader.supportsAnimation() && reader.imageCount() != 1) {
                    // 动图头像：逐帧播放，绘制时裁成圆形；控件隐藏时暂停
                    movie = new QMovie(path, QByteArray(), this);
                    movie->setCacheMode(QMovie::CacheAll);
                    QObject::connect(movie, &QMovie::frameChanged, this, [this] { update(); });
                    if (isVisible()) movie->start();
                } else {
                    reader.setScaledSize(native.scaled(side * 3, side * 3, Qt::KeepAspectRatioByExpanding));
                    photo = reader.read();
                }
            }
        }
        displayName = name; photoPath = path; speaking = talking; themeStamp = themeRevision();
        update();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const QRectF box(4, 4, side, side);
        if (backdrop) { painter.setPen(Qt::NoPen); painter.setBrush(themeColors().inspector); painter.drawEllipse(box.adjusted(-3.5, -3.5, 3.5, 3.5)); }
        if (displayName.isEmpty()) {
            painter.setPen(Qt::NoPen); painter.setBrush(themeColors().surface2); painter.drawEllipse(box);
            return;
        }
        const QImage frame = movie && movie->isValid() ? movie->currentImage() : photo;
        if (!frame.isNull()) {
            QPainterPath clip; clip.addEllipse(box);
            painter.save(); painter.setClipPath(clip);
            const int crop = qMin(frame.width(), frame.height());
            painter.drawImage(box, frame, QRectF((frame.width() - crop) / 2.0, (frame.height() - crop) / 2.0, crop, crop));
            painter.restore();
        } else {
            paintInitialAvatar(&painter, box, displayName);
        }
        if (speaking) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(themeColors().talk, side >= 48 ? 2.4 : 1.8));
            painter.drawEllipse(box.adjusted(-2.5, -2.5, 2.5, 2.5));
        }
    }
    void showEvent(QShowEvent *event) override {
        QWidget::showEvent(event);
        if (!movie) return;
        if (movie->state() == QMovie::Paused) movie->setPaused(false);
        else if (movie->state() == QMovie::NotRunning) movie->start();
    }
    void hideEvent(QHideEvent *event) override { QWidget::hideEvent(event); if (movie) movie->setPaused(true); }
private:
    int side;
    QString displayName, photoPath;
    bool speaking = false, backdrop = false;
    quint64 themeStamp = 0;
    QImage photo;
    QPointer<QMovie> movie;
};

// 按钮勾选时仍用常态图标绘制，避免套用“选中”变体的强调色；状态由图标本身与按钮底色表达
class PlainStateIconEngine final : public QIconEngine {
public:
    explicit PlainStateIconEngine(QIcon icon) : base(std::move(icon)) {}
    QIconEngine *clone() const override { return new PlainStateIconEngine(base); }
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override {
        base.paint(painter, rect, Qt::AlignCenter, mode == QIcon::Disabled ? QIcon::Disabled : QIcon::Normal, QIcon::Off);
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State) override {
        return base.pixmap(size, mode == QIcon::Disabled ? QIcon::Disabled : QIcon::Normal, QIcon::Off);
    }
private:
    QIcon base;
};
QIcon plainStateIcon(const QIcon &icon) { return QIcon(new PlainStateIconEngine(icon)); }

// 语音中心的月亮：未离开时与麦克风、扬声器同为中性灰；离开中为实心黄底上的深色月亮
QIcon moonIcon(const QColor &color) {
    const QByteArray hex = color.name().toLatin1();
    QSvgRenderer renderer(QByteArray("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'><path d='M13.9 9.2A6 6 0 1 1 6.8 2.1a4.7 4.7 0 0 0 7.1 7.1z' fill='none' stroke='") + hex
        + QByteArray("' stroke-width='1.4' stroke-linejoin='round'/><circle cx='12.6' cy='3.2' r='.9' fill='") + hex + QByteArray("'/></svg>"));
    QIcon icon;
    for (int side : {16, 32, 48}) {
        QPixmap pixmap(side, side); pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap); painter.setRenderHint(QPainter::Antialiasing, true); renderer.render(&painter); painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

bool talkingRole(const QString &role) {
    return role == QLatin1String("PLAYER_ON") || role == QLatin1String("PLAYER_COMMANDER_ON");
}

// 个人语音条：显示自己的昵称与所在频道，按钮直接触发原工具栏动作。
// 3.7.10 修正：语音中心状态行放不下时用“…”缩短，不再撑大左侧文字区、挤压右侧三个按钮
class ElidedStatusLabel final : public QLabel {
public:
    using QLabel::QLabel;
    QSize minimumSizeHint() const override { return QSize(fontMetrics().horizontalAdvance(QStringLiteral("● …")), QLabel::minimumSizeHint().height()); }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setPen(palette().color(foregroundRole()));
        painter.setFont(font());
        const QRect area = contentsRect();
        painter.drawText(area, Qt::AlignLeft | Qt::AlignVCenter, fontMetrics().elidedText(text(), Qt::ElideRight, area.width()));
    }
};

class VoiceDock final : public QWidget {
public:
    VoiceDock(QMainWindow *window, QTabWidget *servers, const WorkspaceIconProvider &icons, const WorkspaceStateResolver &states)
        : QWidget(nullptr), window(window), servers(servers), icons(icons), states(states) {
        setObjectName(QLatin1String(DockName));
        setAttribute(Qt::WA_StyledBackground, true);
        auto *layout = new QBoxLayout(QBoxLayout::TopToBottom, this);
        mainLayout = layout;
        layout->setContentsMargins(10, 10, 10, 10);
        layout->setSpacing(10);
        auto *top = new QHBoxLayout;
        top->setSpacing(6);
        avatar = new AvatarBadge(34, this);
        auto *texts = new QVBoxLayout;
        texts->setSpacing(1);
        name = new ElidedStatusLabel(this);
        name->setObjectName(QStringLiteral("MacLightDockName"));
        status = new ElidedStatusLabel(this);
        status->setObjectName(QStringLiteral("MacLightDockStatus"));
        status->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        texts->addWidget(name);
        // 3.7.10 个人定制：状态行后面加当前输入模式标签（方案 A），只在已连接时显示
        auto *statusRow = new QHBoxLayout;
        statusRow->setSpacing(8);
        statusRow->addWidget(status, 0);
        modeTag = createVoiceModeStatusTag(this);
        modeTag->hide();
        statusRow->addWidget(modeTag, 1);
        texts->addLayout(statusRow);
        top->addWidget(avatar);
        top->addLayout(texts, 1);
        layout->addLayout(top);
        auto *buttons = new QHBoxLayout;
        buttons->setSpacing(6);
        // 三个分体按钮：主体切换原动作，右侧箭头展开原下拉菜单
        mic = dockButton(QStringLiteral("麦克风静音"), QStringLiteral("麦克风"), QStringLiteral("点击开关麦克风，箭头展开更多"));
        speaker = dockButton(QStringLiteral("音箱/耳机静音"), QStringLiteral("扬声器"), QStringLiteral("点击开关扬声器，箭头展开更多"));
        away = dockButton(QStringLiteral("切换离开状态"), QStringLiteral("离开"), QStringLiteral("点击切换离开状态，箭头设置离开留言"));
        for (QToolButton *button : {mic, speaker, away}) buttons->addWidget(button, 1);
        layout->addLayout(buttons);
        timer = new QTimer(this);
        timer->setInterval(700);
        QObject::connect(timer, &QTimer::timeout, this, [this] { refresh(); });
        timer->start();
        refresh();
    }
    // 窗口很窄时由自适应控制器设置紧凑模式：按钮与头像同一行，只显示图标
    void setCompact(bool value) {
        if (value == compact) return;
        compact = value;
        arrange();
    }
    void refresh() {
        if (!window) return;
        attachMenus();
        QString self, channel;
        QModelIndex selfIndex;
        locateSelf(self, channel, selfIndex);
        const bool wasConnected = status->property("maclightConnected").toBool();
        // 原动作并非都可勾选：按钮高亮以频道树中自己的真实状态为准，可勾选的原动作作为补充
        const QString selfRole = !self.isEmpty() && states ? states(qvariant_cast<QIcon>(selfIndex.data(Qt::DecorationRole))) : QString();
        const QHash<QToolButton *, QString> roleFor{{mic, QStringLiteral("INPUT_MUTED")}, {speaker, QStringLiteral("OUTPUT_MUTED")}, {away, QStringLiteral("AWAY")}};
        for (QToolButton *button : {mic, speaker, away}) {
            QAction *action = boundAction(button);
            const bool on = action && action->isCheckable() ? action->isChecked() : selfRole == roleFor.value(button);
            if (button->isChecked() != on) button->setChecked(on);
            button->setEnabled(action && action->isEnabled());
            // 3.7.13：原动作状态一变就刷新（不等 0.7 秒轮询），离开提醒条随点击立即出现
            if (action && !action->property("maclightDockHooked").toBool()) {
                action->setProperty("maclightDockHooked", true);
                QObject::connect(action, &QAction::changed, this, [this] {
                    if (refreshQueued) return;
                    refreshQueued = true;
                    QTimer::singleShot(0, this, [this] { refreshQueued = false; refresh(); });
                });
            }
        }
        // 开着显示常规图标，关闭/静音时显示带斜线的状态图标；主题或状态变化时才更换
        const QString key = QStringLiteral("%1|%2|%3|%4").arg(mic->isChecked()).arg(speaker->isChecked()).arg(away->isChecked()).arg(themeRevision());
        if (key != iconKey) {
            iconKey = key;
            mic->setIcon(plainStateIcon(icons(mic->isChecked() ? QStringLiteral("INPUT_MUTED") : QStringLiteral("CAPTURE"))));
            speaker->setIcon(plainStateIcon(icons(speaker->isChecked() ? QStringLiteral("OUTPUT_MUTED") : QStringLiteral("PLAYBACK"))));
            // 未离开时月亮为中性灰（与旁边两个按钮一致）；离开中为实心黄底配深色月亮
            away->setIcon(moonIcon(away->isChecked() ? QColor(QStringLiteral("#1A1500")) : themeColors().icon));
            const QString awayText = away->isChecked() ? QStringLiteral("离开中") : QStringLiteral("离开");
            if (away->text() != awayText) away->setText(awayText);
            // 右侧下拉箭头区按状态显式着色（样式表的 :checked 对箭头子控件判断不可靠，改用属性）
            const QHash<QToolButton *, QString> stateName{{mic, QStringLiteral("mic")}, {speaker, QStringLiteral("speaker")}, {away, QStringLiteral("away")}};
            for (QToolButton *button : {mic, speaker, away}) {
                const QString state = button->isChecked() ? stateName.value(button) : QString();
                if (button->property("maclightDockState").toString() == state) continue;
                button->setProperty("maclightDockState", state);
                button->style()->unpolish(button); button->style()->polish(button);
            }
        }
        // 文字与样式只在真正变化时更新：重复的样式刷新会触发全局外观重算，导致窗口与菜单闪烁
        const auto setText = [](QLabel *label, const QString &text) { if (label->text() != text) label->setText(text); };
        QString awayMessage;
        if (self.isEmpty()) {
            setText(name, QStringLiteral("未连接"));
            setText(status, QStringLiteral("尚未连接服务器"));
            status->setProperty("maclightConnected", false);
            avatar->setSource(QString(), QString(), false);
        } else {
            // 开启“在昵称旁边显示离开消息”时，原昵称末尾带“[留言]”；语音中心只显示昵称，留言放到提醒条
            QString plain = self;
            static const QRegularExpression trailing(QStringLiteral("\\s*\\[([^\\]]*)\\]\\s*$"));
            const QRegularExpressionMatch match = trailing.match(self);
            if (away->isChecked() && match.hasMatch()) { awayMessage = match.captured(1).trimmed(); plain = self.left(match.capturedStart()); }
            setText(name, plain);
            setText(status, QStringLiteral("● 已连接 · ") + channel);
            status->setProperty("maclightConnected", true);
            const QString role = states ? states(qvariant_cast<QIcon>(selfIndex.data(Qt::DecorationRole))) : QString();
            avatar->setSource(plain, nativeUserAvatarPath(selfIndex), talkingRole(role));
        }
        if (wasConnected != status->property("maclightConnected").toBool()) { status->style()->unpolish(status); status->style()->polish(status); }
        if (modeTag) setVoiceModeStatusTagConnected(modeTag, status->property("maclightConnected").toBool());
        updateNotice(!self.isEmpty() && away->isChecked(), awayMessage);
    }
    // 自己处于离开状态时，频道树顶部显示提醒条；“回来”直接触发原离开动作
    void setAwayNotice(QWidget *bar, QLabel *text, QToolButton *back) {
        notice = bar; noticeText = text;
        QObject::connect(back, &QToolButton::clicked, this, [this] {
            if (QAction *original = boundAction(away)) original->trigger();
            QTimer::singleShot(150, this, [this] { refresh(); });
            QTimer::singleShot(600, this, [this] { refresh(); });
        });
        refresh();
    }
private:
    QPointer<QWidget> notice;
    QPointer<QLabel> noticeText;
    void updateNotice(bool visible, const QString &message) {
        if (!notice || !noticeText) return;
        const QString text = message.isEmpty() ? QStringLiteral("你当前处于离开状态") : QStringLiteral("你当前处于离开状态 · ") + message;
        if (noticeText->text() != text) noticeText->setText(text);
        // 3.7.13：提醒条出现会让频道树整体下移。第一次切换立即生效；之后 0.4 秒内的连续切换只按最后结果处理一次，
        // 快速开关离开状态时最多每 0.4 秒重排一次，不会来回跳。
        const bool shown = !notice->isHidden();
        if (visible == shown) return;
        const qint64 waited = noticeChanged.isValid() ? noticeChanged.elapsed() : 400;
        if (waited >= 400) { notice->setVisible(visible); noticeChanged.start(); return; }
        if (noticePending) return;
        noticePending = true;
        QTimer::singleShot(int(400 - waited) + 20, this, [this] { noticePending = false; refresh(); });
    }
    QElapsedTimer noticeChanged;
    bool noticePending = false;
    bool refreshQueued = false;
private:
    QPointer<QMainWindow> window;
    QPointer<QTabWidget> servers;
    WorkspaceIconProvider icons;
    WorkspaceStateResolver states;
    AvatarBadge *avatar = nullptr;
    QLabel *name = nullptr, *status = nullptr;
    QWidget *modeTag = nullptr;
    QBoxLayout *mainLayout = nullptr;
    bool compact = false;
    int arrangement = -1;   // 0 上下两行；1 宽屏单行（带文字）；2 紧凑单行（仅图标）
    void resizeEvent(QResizeEvent *event) override { QWidget::resizeEvent(event); arrange(); }
    void arrange() {
        const int wanted = compact ? 2 : width() >= 560 ? 1 : 0;
        if (wanted == arrangement || !mainLayout) return;
        arrangement = wanted;
        mainLayout->setDirection(wanted == 0 ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        mainLayout->setStretch(0, wanted == 0 ? 0 : 1);   // 单行时头像与名字占满左侧，按钮靠右
        // 外框由样式表 margin:8px 向内缩进绘制，布局边距需再加 8 像素，按钮才能完整落在外框之内
        constexpr int frame = 8;
        if (wanted == 0) mainLayout->setContentsMargins(frame + 10, frame + 10, frame + 10, frame + 10);
        else mainLayout->setContentsMargins(frame + 10, frame + 5, frame + 6, frame + 5);
        for (QToolButton *button : {mic, speaker, away}) {
            button->setToolButtonStyle(wanted == 2 ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextUnderIcon);
            button->setFixedHeight(wanted == 2 ? 34 : 38);
            if (wanted == 0) { button->setMinimumWidth(0); button->setMaximumWidth(QWIDGETSIZE_MAX); button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); }
            else { button->setFixedWidth(wanted == 2 ? 48 : 96); button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed); }
        }
    }
    QToolButton *mic = nullptr, *speaker = nullptr, *away = nullptr;
    QPointer<QMenu> micMenu;
    QHash<QToolButton *, QPointer<QAction>> bound;
    QString iconKey;
    // 原动作文字会随状态变化（如“音箱/静音开启”），因此首次解析后绑定动作对象本身，不再按文字查找
    QAction *boundAction(QToolButton *button) {
        if (QAction *existing = bound.value(button)) return existing;
        if (!window) return nullptr;
        QAction *resolved = nullptr;
        const auto fromButton = [this](const char *name) -> QAction * {
            auto *original = window->findChild<QToolButton *>(QLatin1String(name));
            return original ? original->defaultAction() : nullptr;
        };
        if (button == speaker) resolved = fromButton("SpeakerMuteButton");
        if (button == away) resolved = fromButton("AwayButton");
        if (button == mic) {
            for (QAction *action : window->findChildren<QAction *>()) {
                if (plainText(action->text()) != QStringLiteral("麦克风静音")) continue;
                for (QWidget *owner : action->associatedWidgets()) if (qobject_cast<QToolBar *>(owner)) { resolved = action; break; }
                if (resolved) break;
            }
        }
        if (!resolved) resolved = findAction(window, button->property("maclightAction").toString());
        if (resolved) bound.insert(button, resolved);
        return resolved;
    }
    // 下拉菜单直接复用原工具栏按钮的菜单；麦克风组合两个原动作
    void attachMenus() {
        if (!window) return;
        const auto original = [this](const char *name) -> QMenu * {
            auto *button = window->findChild<QToolButton *>(QLatin1String(name));
            return button ? button->menu() : nullptr;
        };
        if (QMenu *menu = original("SpeakerMuteButton")) { if (speaker->menu() != menu) speaker->setMenu(menu); }
        if (QMenu *menu = original("AwayButton")) { if (away->menu() != menu) away->setMenu(menu); }
        if (!micMenu) {
            QAction *mute = findAction(window, QStringLiteral("麦克风静音"));
            QAction *enable = findAction(window, QStringLiteral("麦克风启用"));
            if (mute || enable) {
                micMenu = new QMenu(this);
                if (mute) micMenu->addAction(mute);
                if (enable) micMenu->addAction(enable);
                mic->setMenu(micMenu);
            }
        }
    }
    QTimer *timer = nullptr;
    QToolButton *dockButton(const QString &action, const QString &label, const QString &tip) {
        auto *button = new QToolButton(this);
        button->setObjectName(QStringLiteral("MacLightDockButton"));
        button->setProperty("maclightAction", action);
        button->setText(label);
        button->setToolTip(tip);
        button->setCheckable(true);
        button->setFocusPolicy(Qt::NoFocus);
        button->setFixedHeight(38);
        button->setIconSize(QSize(16, 16));
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setPopupMode(QToolButton::MenuButtonPopup);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        QObject::connect(button, &QToolButton::clicked, this, [this, button] {
            if (!window) return;
            if (QAction *original = boundAction(button)) original->trigger();
            // 状态以原客户端回传为准，稍后刷新
            QTimer::singleShot(150, this, [this] { refresh(); });
            QTimer::singleShot(600, this, [this] { refresh(); });
        });
        return button;
    }
    // 原频道树中自己的条目以粗体显示；只读取模型，不修改选择或展开状态。
    void locateSelf(QString &self, QString &channel, QModelIndex &found) {
        if (!servers || !servers->currentWidget()) return;
        auto *tree = servers->currentWidget()->findChild<QTreeView *>(QStringLiteral("ServerTreeView"));
        if (!tree || !tree->model()) return;
        QAbstractItemModel *model = tree->model();
        std::function<bool(const QModelIndex &)> walk = [&](const QModelIndex &parent) -> bool {
            for (int row = 0; row < model->rowCount(parent); ++row) {
                const QModelIndex index = model->index(row, 0, parent);
                const QVariant font = model->data(index, Qt::FontRole);
                if (font.canConvert<QFont>() && font.value<QFont>().bold() && parent.parent().isValid()) {
                    self = model->data(index, Qt::DisplayRole).toString();
                    channel = model->data(parent, Qt::DisplayRole).toString();
                    found = index;
                    return true;
                }
                if (walk(index)) return true;
            }
            return false;
        };
        walk(QModelIndex());
    }
};

// 资料栏头部（3.7.3 方案 A）：服务器横幅缩成 72 像素高的头图并向下渐隐，圆形头像压在头图下沿，状态标签在头像右侧。
// 头像与状态跟随频道树中“被选中”的用户（与原资料面板显示的对象一致）；未选中用户时只保留头图。
// 原横幅控件仍保留在原位置（高度压为 0），继续负责下载、轮换与点击打开链接，头图只读取它当前的画面。
class ProfileHeader final : public QWidget {
public:
    ProfileHeader(QTreeView *tree, QLabel *banner, const WorkspaceStateResolver &states)
        : QWidget(nullptr), tree(tree), banner(banner), states(states) {
        setObjectName(QStringLiteral("MacLightProfileHeader"));
        setAttribute(Qt::WA_StyledBackground, true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        avatar = new AvatarBadge(60, this);
        avatar->setBackdrop(true);
        status = new QLabel(this);
        status->setObjectName(QStringLiteral("MacLightProfileStatus"));
        status->setAlignment(Qt::AlignCenter);
        if (banner) {
            banner->setMinimumHeight(0);
            banner->setMaximumHeight(0);
            banner->installEventFilter(this);
            setCursor(Qt::ArrowCursor);
        }
        timer = new QTimer(this);
        timer->setInterval(400);
        QObject::connect(timer, &QTimer::timeout, this, [this] { refresh(); });
        timer->start();
        refresh();
    }
    void refresh() {
        watchBanner();
        const bool hasBanner = !bannerFrame().isNull();
        QModelIndex index;
        if (tree && tree->selectionModel()) {
            const QModelIndexList selected = tree->selectionModel()->selectedRows();
            if (!selected.isEmpty()) index = selected.first();
        }
        const QString role = index.isValid() && states ? states(qvariant_cast<QIcon>(index.data(Qt::DecorationRole))) : QString();
        const bool user = !role.isEmpty();
        if (user) {
            const QString name = index.data(Qt::DisplayRole).toString();
            avatar->setSource(name, nativeUserAvatarPath(index), talkingRole(role));
            static const QHash<QString, QString> labels{
                {QStringLiteral("PLAYER_ON"), QStringLiteral("● 正在说话")}, {QStringLiteral("PLAYER_COMMANDER_ON"), QStringLiteral("● 正在说话（频道指挥）")},
                {QStringLiteral("PLAYER_OFF"), QStringLiteral("在线")}, {QStringLiteral("PLAYER_COMMANDER_OFF"), QStringLiteral("在线（频道指挥）")},
                {QStringLiteral("PLAYER_WHISPER"), QStringLiteral("悄悄话")}, {QStringLiteral("INPUT_MUTED"), QStringLiteral("麦克风已关闭")},
                {QStringLiteral("INPUT_MUTED_LOCAL"), QStringLiteral("已被你本地静音")}, {QStringLiteral("HARDWARE_INPUT_MUTED"), QStringLiteral("没有可用的麦克风")},
                {QStringLiteral("OUTPUT_MUTED"), QStringLiteral("扬声器已静音")}, {QStringLiteral("HARDWARE_OUTPUT_MUTED"), QStringLiteral("没有可用的扬声器")},
                {QStringLiteral("AWAY"), QStringLiteral("离开")}};
            QString text = labels.value(role, QStringLiteral("在线"));
            static const QRegularExpression awayMessage(QStringLiteral("\\[([^\\]]+)\\]\\s*$"));
            const QRegularExpressionMatch away = awayMessage.match(name);
            if (role == QLatin1String("AWAY") && away.hasMatch()) text = QStringLiteral("离开：") + away.captured(1).trimmed();
            const QString tone = talkingRole(role) ? QStringLiteral("talk")
                : role.contains(QLatin1String("OUTPUT")) ? QStringLiteral("danger")
                : role.contains(QLatin1String("INPUT")) ? QStringLiteral("warn")
                : role == QLatin1String("AWAY") ? QStringLiteral("away") : QStringLiteral("normal");
            if (status->text() != text) { status->setText(text); status->adjustSize(); }
            if (status->property("maclightTone").toString() != tone) {
                status->setProperty("maclightTone", tone);
                status->style()->unpolish(status); status->style()->polish(status);
                status->adjustSize();
            }
        }
        if (user == avatar->isHidden()) { avatar->setVisible(user); status->setVisible(user); }
        if (hasBanner != showingBanner) { showingBanner = hasBanner; update(); }
        const int height = user ? (hasBanner ? BannerHeight - 34 : 8) + avatar->height() + 4 : (hasBanner ? BannerHeight + 6 : 0);
        if (height != fixedHeight) { fixedHeight = height; setFixedHeight(height); place(); }
        const bool visible = height > 0;
        if (visible == isHidden()) setVisible(visible);
    }
protected:
    static constexpr int BannerHeight = 72;
    void resizeEvent(QResizeEvent *event) override { QWidget::resizeEvent(event); place(); }
    void paintEvent(QPaintEvent *event) override {
        QWidget::paintEvent(event);
        const QPixmap frame = bannerFrame();
        if (frame.isNull() || width() <= 0) return;
        const qreal ratio = devicePixelRatioF();
        const QSize target(width(), BannerHeight);
        QImage image(target * ratio, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(ratio);
        image.fill(Qt::transparent);
        {
            QPainter painter(&image);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            QPainterPath clip; clip.addRoundedRect(QRectF(QPointF(), QSizeF(target)), 8, 8);
            painter.setClipPath(clip);
            // 等比铺满后居中裁切，不拉伸横幅
            const QSizeF source = QSizeF(frame.size()) / frame.devicePixelRatioF();
            const qreal scale = qMax(target.width() / source.width(), target.height() / source.height());
            const QSizeF drawn = source * scale;
            painter.drawPixmap(QRectF(QPointF((target.width() - drawn.width()) / 2, (target.height() - drawn.height()) / 2), drawn), frame, QRectF(frame.rect()));
            // 下半部分渐隐，头像压在渐隐处
            painter.setClipping(false);
            painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            QLinearGradient fade(0, 0, 0, target.height());
            fade.setColorAt(0.0, QColor(0, 0, 0, 255));
            fade.setColorAt(0.45, QColor(0, 0, 0, 255));
            fade.setColorAt(1.0, QColor(0, 0, 0, 0));
            painter.fillRect(QRect(QPoint(), target), fade);
        }
        QPainter painter(this);
        painter.drawImage(QPointF(0, 0), image);
    }
    // 点击头图等同点击原横幅（原横幅可设置点击打开的链接）
    void mouseReleaseEvent(QMouseEvent *event) override {
        QWidget::mouseReleaseEvent(event);
        if (!banner || !showingBanner || event->button() != Qt::LeftButton || event->pos().y() >= BannerHeight - 34) return;
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(0, 0), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(0, 0), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(banner, &press);
        QCoreApplication::sendEvent(banner, &release);
    }
    // 原横幅可能在刷新时重设自身高度：保持为 0，由头图代为显示
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched == banner && (event->type() == QEvent::Resize || event->type() == QEvent::Show) && banner->maximumHeight() != 0)
            QTimer::singleShot(0, this, [this] { if (banner) { banner->setMinimumHeight(0); banner->setMaximumHeight(0); } });
        if (watched == banner && (event->type() == QEvent::Hide || event->type() == QEvent::Show)) QTimer::singleShot(0, this, [this] { refresh(); });
        return false;
    }
private:
    QPointer<QTreeView> tree;
    QPointer<QLabel> banner;
    QPointer<QMovie> watchedMovie;
    WorkspaceStateResolver states;
    AvatarBadge *avatar = nullptr;
    QLabel *status = nullptr;
    QTimer *timer = nullptr;
    bool showingBanner = false;
    int fixedHeight = -1;
    QPixmap bannerFrame() const {
        if (!banner || banner->isHidden()) return QPixmap();
        if (QMovie *movie = banner->movie()) if (movie->isValid()) return movie->currentPixmap();
        if (const QPixmap *pixmap = banner->pixmap()) return *pixmap;
        return QPixmap();
    }
    // 动图横幅逐帧刷新头图；横幅更换时重新绑定
    void watchBanner() {
        QMovie *movie = banner ? banner->movie() : nullptr;
        if (movie == watchedMovie) return;
        if (watchedMovie) QObject::disconnect(watchedMovie, nullptr, this, nullptr);
        watchedMovie = movie;
        if (movie) QObject::connect(movie, &QMovie::frameChanged, this, [this] { update(0, 0, width(), BannerHeight); });
        update();
    }
    void place() {
        const int top = showingBanner ? BannerHeight - 34 : 8;
        avatar->move(-2, top);
        const int left = avatar->width() + 4;
        status->move(left, showingBanner ? BannerHeight + 4 : top + (avatar->height() - status->height()) / 2);
    }
};

QWidget *sideHeader(QWidget *parent) {
    auto *header = new QWidget(parent);
    header->setObjectName(QStringLiteral("MacLightSideHeader"));
    header->setAttribute(Qt::WA_StyledBackground, true);
    header->setFixedHeight(52);
    auto *layout = new QHBoxLayout(header);
    layout->setContentsMargins(14, 0, 14, 0);
    auto *title = new QLabel(header);
    title->setObjectName(QStringLiteral("MacLightSideTitle"));
    layout->addWidget(title, 1);
    return header;
}

// 布局记忆（聊天高度）：保存在皮肤设置目录的 layout.json，不写入原客户端配置
int loadLayoutValue(const char *key, int fallback) {
    const QString root = backgroundSettingsDirectory();
    QFile file(QDir(root).filePath(QStringLiteral("layout.json")));
    if (root.isEmpty() || !file.open(QIODevice::ReadOnly) || file.size() > 4096) return fallback;
    return QJsonDocument::fromJson(file.readAll()).object().value(QLatin1String(key)).toInt(fallback);
}
void saveLayoutValue(const char *key, int value) {
    const QString root = backgroundSettingsDirectory();
    if (root.isEmpty()) return;
    QDir().mkpath(root);
    const QString path = QDir(root).filePath(QStringLiteral("layout.json"));
    QJsonObject object;
    { QFile file(path); if (file.open(QIODevice::ReadOnly) && file.size() <= 4096) object = QJsonDocument::fromJson(file.readAll()).object(); }
    object.insert(QLatin1String(key), value);
    QSaveFile output(path);
    if (output.open(QIODevice::WriteOnly)) { output.write(QJsonDocument(object).toJson(QJsonDocument::Compact)); output.commit(); }
}

// 自适应布局：按主窗口内容宽度切换三档；只在档位变化时调整栏宽，不覆盖用户手动拖动的结果
class ResponsiveWorkspace final : public QObject {
public:
    ResponsiveWorkspace(QSplitter *central, QWidget *rail, QWidget *side, QSplitter *right, QWidget *chat, VoiceDock *dock,
        QToolButton *info, QToolButton *chatButton, QLabel *badge)
        : QObject(central), central(central), rail(rail), side(side), right(right), chat(chat), dock(dock), info(info), chatButton(chatButton), badge(badge) {
        setObjectName(QStringLiteral("MacLightResponsive"));
        central->installEventFilter(this);
        side->installEventFilter(this);
        QObject::connect(info, &QToolButton::clicked, this, [this] { toggle(QStringLiteral("info")); });
        QObject::connect(chatButton, &QToolButton::clicked, this, [this] { toggle(QStringLiteral("chat")); });
        QObject::connect(right, &QSplitter::splitterMoved, this, [this] {
            const QList<int> sizes = this->right->sizes();
            if (!overlay && sizes.size() == 2 && sizes[1] > 0) saveLayoutValue("chatHeight", sizes[1]);
        });
        auto *watch = new QTimer(this);
        watch->setInterval(1000);
        QObject::connect(watch, &QTimer::timeout, this, [this] { watchChats(); });
        watch->start();
        QTimer::singleShot(0, this, [this] { update(); restoreChatHeight(); });
    }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::Resize) {
            if (watched == central) update();
            if (watched == side && overlay) placeOverlay();
        }
        return false;
    }
private:
    QPointer<QSplitter> central;
    QPointer<QWidget> rail, side;
    QPointer<QSplitter> right;
    QPointer<QWidget> chat;
    QPointer<VoiceDock> dock;
    QPointer<QToolButton> info, chatButton;
    QPointer<QLabel> badge;
    int mode = -1, unread = 0;
    bool overlay = false;
    QString overlayKind;
    void update() {
        if (!central || !right || !side) return;
        const int width = central->width();
        const int wanted = width >= 1200 ? 2 : width >= 720 ? 1 : 0;
        if (wanted == mode) return;
        mode = wanted;
        if (mode > 0) {
            closeOverlay();
            if (central->indexOf(right) < 0) central->insertWidget(2, right);
            right->show();
            const int railWidth = rail ? rail->width() : 64;
            const int rightWidth = mode == 2 ? 380 : 300;
            central->setSizes(QList<int>{railWidth, qMax(220, width - railWidth - rightWidth - 2), rightWidth});
            unread = 0;
        } else {
            right->hide();
        }
        info->setVisible(mode == 0);
        chatButton->setVisible(mode == 0);
        if (dock) dock->setCompact(mode == 0);
        refreshBadge();
    }
    void restoreChatHeight() {
        if (!right) return;
        const int total = qMax(1, right->height());
        const int chatHeight = qBound(120, loadLayoutValue("chatHeight", 230), qMax(120, total - 160));
        right->setSizes(QList<int>{qMax(1, total - chatHeight), chatHeight});
    }
    // 窄窗口：右栏以浮层形式盖在频道树上（仍属于原主窗口内容区），再次点击或窗口变宽时收回
    void toggle(const QString &kind) {
        if (mode != 0 || !right || !side) return;
        if (overlay && overlayKind == kind) { closeOverlay(); return; }
        if (!overlay) {
            central->setUpdatesEnabled(false);
            right->setParent(side);
            central->setUpdatesEnabled(true);
            overlay = true;
        }
        overlayKind = kind;
        right->setProperty("maclightOverlay", true);
        right->style()->unpolish(right); right->style()->polish(right);
        placeOverlay();
        right->show();
        right->raise();
        // 浮层中只显示所选的一块：“聊天”只显示聊天，“资料”只显示资料
        if (QWidget *profile = right->widget(0)) profile->setVisible(kind != QLatin1String("chat"));
        if (chat) chat->setVisible(kind == QLatin1String("chat"));
        if (kind == QLatin1String("chat")) unread = 0;
        info->setChecked(kind == QLatin1String("info"));
        chatButton->setChecked(kind == QLatin1String("chat"));
        refreshBadge();
    }
    void placeOverlay() {
        if (!right || !side) return;
        const int left = qMin(56, side->width() / 6);
        const int top = 52;   // 保留服务器名一栏，可继续点按钮切换或关闭
        right->setGeometry(left, top, side->width() - left, side->height() - top);
    }
    void closeOverlay() {
        if (!overlay || !right || !central) return;
        overlay = false;
        right->hide();
        right->setProperty("maclightOverlay", false);
        right->style()->unpolish(right); right->style()->polish(right);
        if (QWidget *profile = right->widget(0)) profile->show();
        if (chat) chat->show();
        central->insertWidget(2, right);
        if (mode == 0) right->hide();
        if (info) info->setChecked(false);
        if (chatButton) chatButton->setChecked(false);
        restoreChatHeight();
    }
    // 窄窗口下聊天收起时，统计新消息数显示在“聊天”按钮角标上
    void watchChats() {
        if (!chat) return;
        for (QTextEdit *edit : chat->findChildren<QTextEdit *>()) {
            if (!edit->inherits("ChatTab") || edit->property("maclightUnreadHook").toBool()) continue;
            edit->setProperty("maclightUnreadHook", true);
            QObject::connect(edit->document(), &QTextDocument::contentsChange, this, [this](int, int, int added) {
                if (added <= 0 || mode != 0 || (overlay && overlayKind == QLatin1String("chat"))) return;
                ++unread;
                refreshBadge();
            });
        }
    }
    void refreshBadge() {
        if (!badge) return;
        const bool visible = mode == 0 && unread > 0;
        badge->setText(unread > 99 ? QStringLiteral("99+") : QString::number(unread));
        badge->adjustSize();
        badge->setMinimumWidth(16);
        if (chatButton) badge->move(chatButton->width() - badge->width() + 2, -2);
        badge->setVisible(visible);
        if (visible) badge->raise();
    }
};
// 每个服务器标签的资料面板移入右侧叠放容器；原服务器视图销毁时同步销毁，保持原生命周期。
void adoptProfiles(QTabWidget *servers, QStackedWidget *inspector, const WorkspaceStateResolver &states) {
    for (int i = 0; i < servers->count(); ++i) {
        auto *view = qobject_cast<QSplitter *>(servers->widget(i));
        if (!view || !view->inherits("ServerView")) continue;
        QWidget *pane = view->property("maclightInspectorPane").value<QWidget *>();
        if (!pane) {
            if (view->count() != 2) continue;
            QWidget *treePane = view->widget(0);
            QWidget *infoPane = view->widget(1);
            if (!treePane || !infoPane || !infoPane->findChild<QTextEdit *>(QStringLiteral("InfoFrame"))) continue;
            if (!treePane->findChild<QTreeView *>(QStringLiteral("ServerTreeView"))) continue;
            inspector->addWidget(infoPane);
            // 横幅图与资料文本左右留白，不再贴边
            if (infoPane->layout()) { infoPane->layout()->setContentsMargins(14, 8, 14, 0); infoPane->layout()->setSpacing(4); }
            // 头像区紧跟原横幅（原横幅压为 0 高，由头像区头图代为显示）；找不到原横幅时放在最上方
            if (auto *box = qobject_cast<QBoxLayout *>(infoPane->layout())) {
                int at = 0;
                QLabel *banner = nullptr;
                for (int k = 0; k < box->count(); ++k) if (QWidget *w = box->itemAt(k)->widget()) if (w->inherits("Banner")) { at = k + 1; banner = qobject_cast<QLabel *>(w); break; }
                box->insertWidget(at, new ProfileHeader(treePane->findChild<QTreeView *>(QStringLiteral("ServerTreeView")), banner, states));
            }
            infoPane->setProperty("maclightProfileChatSection", QStringLiteral("profile"));
            if (auto *info = infoPane->findChild<QTextEdit *>(QStringLiteral("InfoFrame"))) { info->setProperty("maclightInspector", true); info->setProperty("maclightProfileChatLayout", true); }
            view->setProperty("maclightInspectorPane", QVariant::fromValue<QWidget *>(infoPane));
            view->setHandleWidth(0);
            treePane->setProperty("maclightProfileChatSection", QStringLiteral("tree"));
            // B 方案频道树显示行内头像，不设置紧凑行标记
            QPointer<QWidget> guarded = infoPane;
            QObject::connect(view, &QObject::destroyed, inspector, [guarded] { delete guarded.data(); });
            pane = infoPane;
        }
        if (i == servers->currentIndex() && inspector->currentWidget() != pane) inspector->setCurrentWidget(pane);
    }
}
}

void applyWorkspaceLayout(QMainWindow *window, const QJsonObject &configuration, const WorkspaceIconProvider &icons,
    const WorkspaceStateResolver &states) {
    if (!window || !window->isVisible()) return;
    auto *central = qobject_cast<QSplitter *>(window->centralWidget());
    if (!central) return;
    const QJsonObject settings = configuration.value(QStringLiteral("workspace")).toObject();
    auto *serversHost = window->findChild<QWidget *>(QStringLiteral("MainWindowServerTabsWidget"));
    auto *chat = window->findChild<QWidget *>(QStringLiteral("MainWindowChatWidget"));
    if (!serversHost || !chat) return;
    auto *servers = serversHost->findChild<QTabWidget *>();
    if (!servers || !servers->inherits("ServerViewManager")) return;

    auto *side = central->findChild<QWidget *>(QLatin1String(SideName), Qt::FindDirectChildrenOnly);
    auto *inspectorHost = window->findChild<QWidget *>(QLatin1String(InspectorName));
    auto *inspector = inspectorHost ? inspectorHost->findChild<QStackedWidget *>(QStringLiteral("MacLightInspectorStack")) : nullptr;
    auto *rail = static_cast<ServerRail *>(central->findChild<QWidget *>(QLatin1String(RailName), Qt::FindDirectChildrenOnly));
    if (!side) {
        if (central->count() != 2 || central->widget(0) != serversHost || central->widget(1) != chat) return;
        // 中央分隔器保持原对象，只改方向并插入新的栏位；原程序仍可通过 centralWidget() 取得它。
        central->setOrientation(Qt::Horizontal);
        central->setContentsMargins(0, 0, 0, 0);
        central->setHandleWidth(1);
        central->setChildrenCollapsible(false);

        rail = new ServerRail(window, servers, icons);
        side = new QWidget;
        side->setObjectName(QLatin1String(SideName));
        side->setAttribute(Qt::WA_StyledBackground, true);
        auto *column = new QVBoxLayout(side);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(0);
        column->addWidget(sideHeader(side));
        // 原工具栏移入侧栏并隐藏（v2 方案）：语音操作由底部语音中心承担，原动作与下拉菜单对象全部保留
        QToolBar *movedBar = nullptr;
        for (QToolBar *bar : window->findChildren<QToolBar *>()) {
            if (bar->parentWidget() != window || bar->orientation() != Qt::Horizontal) continue;
            window->removeToolBar(bar);
            bar->setParent(side);
            bar->setMovable(false);
            bar->setFloatable(false);
            bar->setIconSize(QSize(18, 18));
            bar->setMinimumHeight(0);
            bar->setProperty("maclightSideToolbar", true);
            if (bar->layout()) bar->layout()->setContentsMargins(8, 6, 8, 6);
            column->addWidget(bar);
            bar->hide();
            bar->setProperty("maclightHiddenToolbar", true);
            movedBar = bar;
            break;
        }
        // “订阅频道”放到服务器名右侧，直接绑定原动作，图标、提示与状态随原动作同步
        if (auto *header = side->findChild<QWidget *>(QStringLiteral("MacLightSideHeader"))) if (movedBar && header->layout()) {
            for (QAction *action : movedBar->actions()) {
                if (!plainText(action->text()).startsWith(QStringLiteral("切换该服务器的浏览模式"))) continue;
                auto *tool = new QToolButton(header);
                tool->setObjectName(QStringLiteral("MacLightHeaderTool"));
                tool->setDefaultAction(action);
                tool->setAutoRaise(true);
                tool->setIconSize(QSize(16, 16));
                tool->setFixedSize(28, 28);
                tool->setToolButtonStyle(Qt::ToolButtonIconOnly);
                header->layout()->addWidget(tool);
                break;
            }
        }
        // 离开提醒条（方案 C）：默认隐藏，自己离开时显示在频道树上方
        auto *notice = new QWidget(side);
        notice->setObjectName(QStringLiteral("MacLightAwayNotice"));
        notice->setAttribute(Qt::WA_StyledBackground, true);
        auto *noticeRow = new QHBoxLayout(notice);
        // 外框由样式表 margin 向内缩进（左右上 8、下 2），布局边距需包含这段缩进
        noticeRow->setContentsMargins(8 + 10, 8 + 5, 8 + 5, 2 + 5);
        noticeRow->setSpacing(8);
        auto *noticeIcon = new QLabel(notice);
        noticeIcon->setObjectName(QStringLiteral("MacLightAwayNoticeIcon"));
        {
            // 按 2 倍像素渲染后标记像素比，高分屏下保持清晰
            QPixmap moon = icons(QStringLiteral("AWAY")).pixmap(QSize(32, 32));
            moon.setDevicePixelRatio(2.0);
            noticeIcon->setPixmap(moon);
        }
        auto *noticeText = new QLabel(notice);
        noticeText->setObjectName(QStringLiteral("MacLightAwayNoticeText"));
        noticeText->setTextFormat(Qt::PlainText);
        auto *noticeBack = new QToolButton(notice);
        noticeBack->setObjectName(QStringLiteral("MacLightAwayNoticeBack"));
        noticeBack->setText(QStringLiteral("回来"));
        noticeBack->setToolTip(QStringLiteral("结束离开状态"));
        noticeBack->setCursor(Qt::PointingHandCursor);
        noticeBack->setFocusPolicy(Qt::NoFocus);
        noticeRow->addWidget(noticeIcon);
        noticeRow->addWidget(noticeText, 1);
        noticeRow->addWidget(noticeBack);
        notice->hide();
        column->addWidget(notice);
        column->addWidget(serversHost, 1);
        auto *dock = new VoiceDock(window, servers, icons, states);
        column->addWidget(dock);
        dock->setAwayNotice(notice, noticeText, noticeBack);

        // 窄窗口时使用的“资料”“聊天”按钮（宽窗口隐藏），放在服务器名右侧
        auto *header = side->findChild<QWidget *>(QStringLiteral("MacLightSideHeader"));
        auto makeHeaderButton = [header, &icons](const QString &role, const QString &tip, const QString &name) {
            auto *button = new QToolButton(header);
            button->setObjectName(name);
            button->setIcon(icons(role));
            button->setToolTip(tip);
            button->setCheckable(true);
            button->setAutoRaise(true);
            button->setIconSize(QSize(16, 16));
            button->setFixedSize(28, 28);
            button->hide();
            if (header && header->layout()) static_cast<QBoxLayout *>(header->layout())->insertWidget(1, button);
            return button;
        };
        QToolButton *chatButton = makeHeaderButton(QStringLiteral("MESSAGES"), QStringLiteral("聊天"), QStringLiteral("MacLightChatToggle"));
        QToolButton *infoButton = makeHeaderButton(QStringLiteral("INFO"), QStringLiteral("资料"), QStringLiteral("MacLightInfoToggle"));
        auto *badge = new QLabel(chatButton);
        badge->setObjectName(QStringLiteral("MacLightUnreadBadge"));
        badge->setAlignment(Qt::AlignCenter);
        badge->hide();

        // 右栏 = 上方资料（叠放各服务器的原资料面板）+ 下方聊天，中间分隔条可拖动调整聊天高度
        auto *right = new QSplitter(Qt::Vertical);
        right->setObjectName(QStringLiteral("MacLightRightColumn"));
        right->setChildrenCollapsible(false);
        right->setHandleWidth(9);
        inspectorHost = new QWidget;
        inspectorHost->setObjectName(QLatin1String(InspectorName));
        inspectorHost->setAttribute(Qt::WA_StyledBackground, true);
        auto *inspectorColumn = new QVBoxLayout(inspectorHost);
        inspectorColumn->setContentsMargins(0, 0, 0, 0);
        inspectorColumn->setSpacing(0);
        inspector = new QStackedWidget(inspectorHost);
        inspector->setObjectName(QStringLiteral("MacLightInspectorStack"));
        inspectorColumn->addWidget(inspector, 1);
        right->addWidget(inspectorHost);
        right->addWidget(chat);
        right->setStretchFactor(0, 1);
        right->setStretchFactor(1, 0);
        inspectorHost->setMinimumHeight(140);
        chat->setMinimumHeight(120);

        central->insertWidget(0, rail);
        central->insertWidget(1, side);
        central->insertWidget(2, right);
        central->setStretchFactor(0, 0);
        central->setStretchFactor(1, 1);
        central->setStretchFactor(2, 0);
        if (QSplitterHandle *handle = central->handle(1)) handle->setEnabled(false);
        side->setMinimumWidth(220);
        right->setMinimumWidth(260);
        chat->setMinimumWidth(0);

        // 聊天标签移到上方，原标签对象与关闭、右键行为不变；右栏中聊天留白更紧凑
        if (auto *chatTabs = chat->findChild<QTabWidget *>(QStringLiteral("ChatTabWidget"))) {
            chatTabs->setTabPosition(QTabWidget::North);
            // 3.7.9：标签放不下时不再横向滚动（滚动会把前面的标签裁成半截并出现 ‹ › 箭头），改为均匀缩短并省略文字
            chatTabs->setUsesScrollButtons(false);
            chatTabs->setElideMode(Qt::ElideRight);
            if (QTabBar *bar = chatTabs->tabBar()) bar->setExpanding(false);
        }
        if (chat->layout()) {
            chat->layout()->setContentsMargins(10, 0, 10, 10);
            chat->layout()->setSpacing(6);
        }
        new ResponsiveWorkspace(central, rail, side, right, chat, dock, infoButton, chatButton, badge);
        QObject::connect(servers, &QTabWidget::currentChanged, inspector, [servers, inspector, states] { adoptProfiles(servers, inspector, states); });        central->setProperty("maclightWorkspaceReady", true);
        if (window->layout()) window->layout()->activate();
    }
    if (rail) rail->refresh();
    // 原客户端在启动或切换“工具条”显示时可能重新显示工具栏；v2 方案中保持隐藏
    for (QToolBar *bar : side->findChildren<QToolBar *>())
        if (bar->property("maclightHiddenToolbar").toBool() && bar->isVisible()) bar->hide();
    // 用户要求：Overwolf 相关入口全部移除（工具栏与菜单中的动作都隐藏）；“联系人”只从工具栏移除，菜单保留
    for (QAction *action : window->findChildren<QAction *>())
        if (action->isVisible() && plainText(action->text()).contains(QStringLiteral("Overwolf"), Qt::CaseInsensitive)) action->setVisible(false);
    if (auto *bar = side->findChild<QToolBar *>()) {
        for (QAction *action : bar->actions()) {
            const QString text = plainText(action->text());
            if (text.contains(QStringLiteral("Overwolf"), Qt::CaseInsensitive) || text == QStringLiteral("联系人")) bar->removeAction(action);
        }
    }
    if (auto *title = side->findChild<QLabel *>(QStringLiteral("MacLightSideTitle"))) {
        QString text = servers->count() ? servers->tabText(servers->currentIndex()) : QString();
        text.remove(QLatin1Char('&'));
        if (title->text() != text) title->setText(text);
    }
    if (inspector) adoptProfiles(servers, inspector, states);
}
