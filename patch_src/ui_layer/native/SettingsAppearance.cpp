#include "ThemeEngine.h"
#include "SettingsAppearance.h"
#include "BackgroundAppearance.h"
#include "ConfigImport.h"

#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QKeyEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QStandardItemModel>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QFrame>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QAction>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFileSystemModel>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListView>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSlider>
#include <QtWidgets/QVBoxLayout>
#include <cmath>

namespace {
std::function<void()> nativeExit;
QPointer<QDialog> skinDialog;

QString actionText(QString text) {
    text.remove(QLatin1Char('&'));
    const int suffix = text.lastIndexOf(QLatin1Char('('));
    if (suffix >= 0 && text.endsWith(QLatin1Char(')')) && text.size() - suffix <= 4) text.truncate(suffix);
    return text.trimmed();
}
std::function<void()> verifiedExit(QWidget *parent) {
    if (nativeExit) return nativeExit;
    QSet<QAction *> matches;
    for (QWidget *window : QApplication::topLevelWidgets()) if (auto *main = qobject_cast<QMainWindow *>(window)) {
        for (QMenu *menu : main->findChildren<QMenu *>()) {
            const QString title = actionText(menu->title());
            if (title != QStringLiteral("连接") && title.compare(QStringLiteral("Connections"), Qt::CaseInsensitive) != 0
                && title.compare(QStringLiteral("Connection"), Qt::CaseInsensitive) != 0) continue;
            bool attached = false;
            for (QMenuBar *bar : main->findChildren<QMenuBar *>()) for (QAction *action : bar->actions()) if (action->menu() == menu) attached = true;
            if (!attached) continue;
            for (QAction *action : menu->actions()) {
                const QString label = actionText(action->text());
                if (label != QStringLiteral("退出") && label.compare(QStringLiteral("Quit"), Qt::CaseInsensitive) != 0
                    && label.compare(QStringLiteral("Exit"), Qt::CaseInsensitive) != 0) continue;
                bool shortcut = false;
                for (const QKeySequence &sequence : action->shortcuts()) if (sequence.toString(QKeySequence::PortableText) == QStringLiteral("Ctrl+Q")) shortcut = true;
                if (shortcut && action->isEnabled() && action->isVisible() && !action->isSeparator()) matches.insert(action);
            }
        }
    }
    if (matches.size() != 1) {
        QMessageBox::warning(parent, QStringLiteral("无法导入旧配置"), QStringLiteral("未能唯一确认客户端原生退出动作，未启动导入。请关闭此窗口后重试。"));
        return {};
    }
    const QPointer<QAction> action = *matches.begin();
    return [action] { if (action && action->isEnabled()) action->trigger(); };
}
void showImport(QWidget *parent, const std::function<void()> &beforeExit = {}, bool firstRun = false) {
    const std::function<void()> exit = verifiedExit(parent);
    if (!exit) return;
    showConfigImportDialog(parent, [beforeExit, exit] {
        if (beforeExit) beforeExit();
        QTimer::singleShot(0, qApp, [exit] { exit(); });
    }, firstRun);
}

class BackgroundFileDialog final : public QFileDialog {
public:
    explicit BackgroundFileDialog(QWidget *parent, const QString &desktopDirectory = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation))
        : QFileDialog(parent, QStringLiteral("选择本机背景图片")), desktopDirectory(desktopDirectory) {
        setObjectName(QStringLiteral("MacLightBackgroundFileDialog"));
        setOption(QFileDialog::DontUseNativeDialog, true);
        setOption(QFileDialog::ReadOnly, true);
        setOption(QFileDialog::DontResolveSymlinks, true);
        setFileMode(QFileDialog::ExistingFile); setAcceptMode(QFileDialog::AcceptOpen);
        setNameFilter(QStringLiteral("图片文件 (*.png *.jpg *.jpeg *.webp *.bmp *.gif)"));
        setLabelText(QFileDialog::LookIn, QStringLiteral("查找范围："));
        setLabelText(QFileDialog::FileName, QStringLiteral("图片文件："));
        setLabelText(QFileDialog::FileType, QStringLiteral("文件类型："));
        setLabelText(QFileDialog::Accept, QStringLiteral("选择"));
        setLabelText(QFileDialog::Reject, QStringLiteral("取消"));

        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->addWidget(new QLabel(QStringLiteral("路径："), this));
        location = new QLineEdit(this); location->setObjectName(QStringLiteral("MacLightBackgroundLocation"));
        location->setPlaceholderText(QStringLiteral("粘贴本地目录或图片完整路径，按回车定位"));
        location->setClearButtonEnabled(true); location->installEventFilter(this); row->addWidget(location, 1);
        auto *go = new QPushButton(QStringLiteral("转到"), this); go->setObjectName(QStringLiteral("MacLightBackgroundLocationGo"));
        auto *desktop = new QPushButton(QStringLiteral("桌面"), this); desktop->setObjectName(QStringLiteral("MacLightBackgroundDesktop"));
        go->setAutoDefault(false); desktop->setAutoDefault(false); row->addWidget(go); row->addWidget(desktop);

        // 只给本图片选择器增加路径栏，原文件名、过滤器、侧栏及确认按钮均保留。
        if (auto *grid = qobject_cast<QGridLayout *>(layout())) {
            struct Cell { QLayoutItem *item; int row, column, rowSpan, columnSpan; Qt::Alignment alignment; };
            QList<Cell> cells;
            const int rows = grid->rowCount(), columns = qMax(1, grid->columnCount());
            for (int i = 0; i < grid->count(); ++i) {
                Cell cell{}; grid->getItemPosition(i, &cell.row, &cell.column, &cell.rowSpan, &cell.columnSpan);
                cell.item = grid->itemAt(i); cell.alignment = cell.item->alignment(); cells.append(cell);
            }
            while (grid->count()) grid->takeAt(0);
            for (int i = rows; i > 0; --i) {
                grid->setRowStretch(i, grid->rowStretch(i - 1));
                grid->setRowMinimumHeight(i, grid->rowMinimumHeight(i - 1));
            }
            grid->setRowStretch(0, 0); grid->setRowMinimumHeight(0, 0);
            for (const Cell &cell : cells) grid->addItem(cell.item, cell.row + 1, cell.column, cell.rowSpan, cell.columnSpan, cell.alignment);
            grid->addLayout(row, 0, 0, 1, columns);
        } else if (layout()) layout()->addItem(row);

        locationStatus = new QLabel(this); locationStatus->setObjectName(QStringLiteral("MacLightBackgroundLocationStatus"));
        locationStatus->setTextFormat(Qt::PlainText); locationStatus->setWordWrap(true); locationStatus->hide();
        if (auto *grid = qobject_cast<QGridLayout *>(layout())) grid->addWidget(locationStatus, grid->rowCount(), 0, 1, qMax(1, grid->columnCount()));
        else if (layout()) layout()->addWidget(locationStatus);

        // 由系统已解析的桌面位置生成入口，兼容本地重定向及 OneDrive 桌面。
        const QFileInfo desktopInfo(desktopDirectory);
        const bool desktopAvailable = !desktopDirectory.isEmpty() && desktopInfo.isDir();
        desktop->setEnabled(desktopAvailable);
        desktop->setToolTip(desktopAvailable ? QDir::toNativeSeparators(desktopInfo.absoluteFilePath()) : QStringLiteral("当前桌面不可访问，可在路径栏输入本地目录。"));
        if (desktopAvailable) {
            QList<QUrl> urls = sidebarUrls(); const QUrl desktopUrl = QUrl::fromLocalFile(desktopInfo.absoluteFilePath());
            urls.removeAll(desktopUrl); urls.prepend(desktopUrl); setSidebarUrls(urls);
            // 只改侧栏快捷项的显示文字；不写文件系统模型，也不改 URL、用户目录名或导航信号。
            auto *sidebar = findChild<QListView *>(QStringLiteral("sidebar"));
            auto *urlModel = sidebar ? qobject_cast<QStandardItemModel *>(sidebar->model()) : nullptr;
            if (urlModel) {
                const auto localizeDesktop = [urlModel, desktopUrl] {
                    for (int row = 0; row < urlModel->rowCount(); ++row) {
                        const QModelIndex index = urlModel->index(row, 0);
                        const QMap<int, QVariant> roles = urlModel->itemData(index);
                        bool matches = false;
                        for (const QVariant &value : roles)
                            if (value.userType() == QMetaType::QUrl && value.toUrl() == desktopUrl) { matches = true; break; }
                        if (matches && index.data(Qt::DisplayRole).toString() != QStringLiteral("桌面"))
                            urlModel->setData(index, QStringLiteral("桌面"), Qt::DisplayRole);
                    }
                };
                connect(urlModel, &QAbstractItemModel::dataChanged, this, [localizeDesktop] { localizeDesktop(); });
                connect(urlModel, &QAbstractItemModel::rowsInserted, this, [localizeDesktop] { localizeDesktop(); });
                connect(urlModel, &QAbstractItemModel::modelReset, this, localizeDesktop);
                localizeDesktop();
            }
        }
        setProperty("maclightBackgroundDesktopDirectory", desktopDirectory.isEmpty() ? QString() : desktopInfo.absoluteFilePath());
        location->setText(QDir::toNativeSeparators(directory().absolutePath()));
        connect(go, &QPushButton::clicked, this, [this] { navigate(location->text()); });
        connect(desktop, &QPushButton::clicked, this, [this] { navigate(this->desktopDirectory); });
        connect(this, &QFileDialog::directoryEntered, this, [this](const QString &path) { location->setText(QDir::toNativeSeparators(path)); locationStatus->hide(); });
        for (QFileSystemModel *model : findChildren<QFileSystemModel *>())
            connect(model, &QFileSystemModel::rootPathChanged, this, [this](const QString &path) { location->setText(QDir::toNativeSeparators(path)); locationStatus->hide(); });
    }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched == location && event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
                // 路径栏回车仅定位；由原“选择”按钮确认图片，不借用对话框默认接受动作。
                navigate(location->text()); key->accept(); return true;
            }
        }
        return QFileDialog::eventFilter(watched, event);
    }
private:
    QString desktopDirectory;
    QLineEdit *location = nullptr;
    QLabel *locationStatus = nullptr;
    void fail(const QString &message) { locationStatus->setText(message); locationStatus->show(); }
    void navigate(QString text) {
        text = text.trimmed();
        if (text.size() >= 2 && text.startsWith(QLatin1Char('"')) && text.endsWith(QLatin1Char('"'))) text = text.mid(1, text.size() - 2);
        const QString normalized = QDir::fromNativeSeparators(text);
        const bool drive = normalized.size() >= 3 && ((normalized[0] >= QLatin1Char('A') && normalized[0] <= QLatin1Char('Z'))
            || (normalized[0] >= QLatin1Char('a') && normalized[0] <= QLatin1Char('z'))) && normalized[1] == QLatin1Char(':') && normalized[2] == QLatin1Char('/');
        if (!drive || normalized.contains(QChar::Null)) { fail(QStringLiteral("请输入本地磁盘上的完整目录或图片路径，例如 C:\\Pictures\\背景.png。")); return; }
        const QFileInfo info(QDir::cleanPath(normalized));
        if (!info.exists()) { fail(QStringLiteral("路径不存在，请检查后重试。")); return; }
        if (info.isDir()) {
            setDirectory(info.absoluteFilePath()); location->setText(QDir::toNativeSeparators(directory().absolutePath())); locationStatus->hide(); return;
        }
        const QString suffix = info.suffix().toLower();
        if (!info.isFile() || !QStringList{QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("webp"), QStringLiteral("bmp"), QStringLiteral("gif")}.contains(suffix)) {
            fail(QStringLiteral("请选择支持的本地图片：PNG、JPEG、WebP、BMP 或 GIF。")); return;
        }
        setDirectory(info.absolutePath());
        // Qt 5 在同名文件反复定位时可能不再发出文件名变化通知；沿用原输入框触发原校验。
        location->setFocus(Qt::OtherFocusReason);
        if (auto *fileName = findChild<QLineEdit *>(QStringLiteral("fileNameEdit"))) fileName->clear();
        selectFile(info.absoluteFilePath());
        location->setText(QDir::toNativeSeparators(info.absoluteFilePath()));
        locationStatus->setText(QStringLiteral("已定位图片，请点击“选择”确认。")); locationStatus->show();
    }
};

class BackgroundPreview final : public QWidget {
public:
    explicit BackgroundPreview(QWidget *parent) : QWidget(parent) {
        setObjectName(QStringLiteral("MacLightBackgroundPreview"));
        setProperty("maclightBackgroundOwned", true);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_TranslucentBackground);
        setAutoFillBackground(false);
        setStyleSheet(QStringLiteral("QWidget#MacLightBackgroundPreview { background-color: transparent; }"));
        setMinimumHeight(180);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    QSize sizeHint() const override { return QSize(500, 220); }
protected:
    void paintEvent(QPaintEvent *) override {
        const qreal dpr = devicePixelRatioF();
        const QSize pixels(qMax(1, static_cast<int>(std::ceil(width() * dpr))), qMax(1, static_cast<int>(std::ceil(height() * dpr))));
        QImage layer(pixels, QImage::Format_ARGB32_Premultiplied);
        layer.setDevicePixelRatio(dpr); layer.fill(Qt::transparent);
        const QRectF bounds{QPointF(), QSizeF(size())};
        {
            QPainter painter(&layer);
            const ThemeColors &theme = themeColors();
            painter.fillRect(bounds, theme.surface2);
            const QImage image = backgroundPreviewImage();
            const BackgroundSettings settings = backgroundSettings();
            if (!image.isNull() && !settings.imagePath.isEmpty()) {
                const qreal ratio = qMax(width() / qreal(image.width()), height() / qreal(image.height()));
                const QSizeF cover(image.width() * ratio, image.height() * ratio);
                const QRectF target(bounds.center().x() - cover.width() / 2, bounds.center().y() - cover.height() / 2, cover.width(), cover.height());
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.setOpacity((100 - settings.transparency) / 100.0); painter.drawImage(target, image); painter.setOpacity(1);
            } else {
                painter.setPen(theme.muted);
                painter.drawText(bounds.adjusted(12, 12, -12, -12), Qt::AlignCenter | Qt::TextWordWrap, QStringLiteral("未选择背景，使用默认外观"));
            }
        }
        QImage mask(pixels, QImage::Format_ARGB32_Premultiplied);
        mask.setDevicePixelRatio(dpr); mask.fill(Qt::transparent);
        { QPainter painter(&mask); painter.setRenderHint(QPainter::Antialiasing); painter.setPen(Qt::NoPen); painter.setBrush(Qt::white); painter.drawRoundedRect(bounds, 8, 8); }
        { QPainter painter(&layer); painter.setCompositionMode(QPainter::CompositionMode_DestinationIn); painter.drawImage(QPoint(), mask); }
        QPainter painter(this); painter.drawImage(QPoint(), layer); painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(Qt::NoBrush); painter.setPen(QPen(themeColors().border, 1)); painter.drawRoundedRect(bounds.adjusted(.5, .5, -.5, -.5), 7.5, 7.5);
    }
};

class BackgroundDialog final : public QDialog {
public:
    explicit BackgroundDialog(QWidget *parent) : QDialog(parent), token(beginBackgroundEdit()), draft(backgroundSettings()),
        originalMode(themeMode()), originalAccent(themeAccent()) {
        setObjectName(QStringLiteral("MacLightBackgroundDialog"));
        setWindowTitle(QStringLiteral("外观设置"));
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowModality(Qt::WindowModal);
        resize(600, 600);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(20, 18, 20, 16);
        layout->setSpacing(12);
        // 主题与强调色：切换即实时预览，取消时恢复打开窗口前的设置
        auto *themeForm = new QFormLayout;
        themeForm->setHorizontalSpacing(16);
        themeForm->setVerticalSpacing(12);
        auto *modeRow = new QHBoxLayout;
        modeRow->setSpacing(6);
        modes = new QButtonGroup(this);
        const QList<QPair<QString, QString>> modeItems{{QStringLiteral("dark"), QStringLiteral("深色")}, {QStringLiteral("light"), QStringLiteral("浅色")}, {QStringLiteral("system"), QStringLiteral("跟随系统")}};
        for (const auto &item : modeItems) {
            auto *button = new QPushButton(item.second, this);
            button->setObjectName(QStringLiteral("MacLightThemeMode"));
            button->setCheckable(true);
            button->setProperty("maclightMode", item.first);
            button->setAutoDefault(false);
            modes->addButton(button);
            modeRow->addWidget(button);
        }
        modeRow->addStretch(1);
        themeForm->addRow(QStringLiteral("主题"), modeRow);
        auto *accentRow = new QHBoxLayout;
        accentRow->setSpacing(10);
        accents = new QButtonGroup(this);
        for (const QString &value : themeAccentChoices()) {
            auto *swatch = new QToolButton(this);
            swatch->setObjectName(QStringLiteral("MacLightAccentSwatch"));
            swatch->setCheckable(true);
            swatch->setFixedSize(26, 26);
            swatch->setToolTip(value);
            swatch->setProperty("maclightAccent", value);
            swatch->setCursor(Qt::PointingHandCursor);
            swatch->setStyleSheet(QStringLiteral("QToolButton#MacLightAccentSwatch { background-color: %1; border: 2px solid transparent; border-radius: 13px; }"
                "QToolButton#MacLightAccentSwatch:checked { border: 2px solid palette(text); }").arg(value));
            accents->addButton(swatch);
            accentRow->addWidget(swatch);
        }
        accentRow->addStretch(1);
        themeForm->addRow(QStringLiteral("强调色"), accentRow);
        layout->addLayout(themeForm);
        auto *divider = new QFrame(this); divider->setFrameShape(QFrame::HLine); layout->addWidget(divider);
        connect(modes, QOverload<QAbstractButton *>::of(&QButtonGroup::buttonClicked), this, [this](QAbstractButton *) { submitTheme(); });
        connect(accents, QOverload<QAbstractButton *>::of(&QButtonGroup::buttonClicked), this, [this](QAbstractButton *) { submitTheme(); });
        auto *intro = new QLabel(QStringLiteral("自定义背景：图片只显示在频道树、聊天区和资料栏底下，不影响标题栏、菜单和弹窗。更改会实时预览；应用后保留，取消恢复到上次应用的状态。"), this);
        intro->setWordWrap(true); layout->addWidget(intro);
        auto *fileRow = new QHBoxLayout;
        path = new QLineEdit(this); path->setObjectName(QStringLiteral("MacLightBackgroundPath")); path->setReadOnly(true);
        auto *choose = new QPushButton(QStringLiteral("选择图片…"), this); choose->setObjectName(QStringLiteral("MacLightBackgroundChoose"));
        auto *clear = new QPushButton(QStringLiteral("清除背景"), this); clear->setObjectName(QStringLiteral("MacLightBackgroundClear"));
        fileRow->addWidget(path, 1); fileRow->addWidget(choose); fileRow->addWidget(clear); layout->addLayout(fileRow);
        auto *form = new QFormLayout;
        auto *opacityRow = new QHBoxLayout;
        transparency = new QSlider(Qt::Horizontal, this); transparency->setObjectName(QStringLiteral("MacLightBackgroundTransparency")); transparency->setRange(0, 100);
        transparencyValue = new QLabel(this); transparencyValue->setMinimumWidth(40);
        opacityRow->addWidget(transparency, 1); opacityRow->addWidget(transparencyValue); form->addRow(QStringLiteral("背景透明度"), opacityRow);
        auto *blurRow = new QHBoxLayout;
        blur = new QSlider(Qt::Horizontal, this); blur->setObjectName(QStringLiteral("MacLightBackgroundBlur")); blur->setRange(0, 40);
        blurValue = new QLabel(this); blurValue->setMinimumWidth(40);
        blurRow->addWidget(blur, 1); blurRow->addWidget(blurValue); form->addRow(QStringLiteral("高斯模糊"), blurRow); layout->addLayout(form);
        preview = new BackgroundPreview(this); layout->addWidget(preview, 1);
        status = new QLabel(this); status->setObjectName(QStringLiteral("MacLightBackgroundStatus")); status->setWordWrap(true); layout->addWidget(status);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, this);
        buttons->setObjectName(QStringLiteral("MacLightBackgroundButtons"));
        save = buttons->button(QDialogButtonBox::Save); save->setObjectName(QStringLiteral("MacLightBackgroundSave")); save->setText(QStringLiteral("保存"));
        apply = buttons->button(QDialogButtonBox::Apply); apply->setObjectName(QStringLiteral("MacLightBackgroundApply")); apply->setText(QStringLiteral("应用"));
        buttons->button(QDialogButtonBox::Cancel)->setObjectName(QStringLiteral("MacLightBackgroundCancel")); buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
        layout->addWidget(buttons);
        connect(choose, &QPushButton::clicked, this, [this] { chooseImage(); });
        connect(clear, &QPushButton::clicked, this, [this] { draft.imagePath.clear(); draft.displayName.clear(); submit(); });
        connect(transparency, &QSlider::valueChanged, this, [this](int value) { draft.transparency = value; transparencyValue->setText(QString::number(value) + QLatin1Char('%')); submit(); });
        connect(blur, &QSlider::valueChanged, this, [this](int value) { draft.gaussianBlur = value; blurValue->setText(QString::number(value)); submit(); });
        connect(save, &QPushButton::clicked, this, [this] { if (saveChanges()) { cancelBackground(token); token = 0; accept(); } });
        connect(apply, &QPushButton::clicked, this, [this] { saveChanges(); });
        connect(buttons->button(QDialogButtonBox::Cancel), &QPushButton::clicked, this, &BackgroundDialog::reject);
        watchBackgroundAppearance(this, [this] { refresh(); });
        refresh();
    }
    ~BackgroundDialog() override { if (token) cancelBackground(token); }
    void reject() override {
        if (token) cancelBackground(token);
        token = 0;
        // 取消时恢复主题与强调色
        if (themeMode() != originalMode || themeAccent() != originalAccent) setThemeAppearance(originalMode, originalAccent);
        QDialog::reject();
    }
    bool hasSession() const { return token != 0; }
private:
    quint64 token;
    BackgroundSettings draft;
    QString originalMode;
    QColor originalAccent;
    QButtonGroup *modes = nullptr, *accents = nullptr;
    void syncThemeControls() {
        for (QAbstractButton *button : modes->buttons()) button->setChecked(button->property("maclightMode").toString() == themeMode());
        for (QAbstractButton *button : accents->buttons()) button->setChecked(QColor(button->property("maclightAccent").toString()) == themeAccent());
    }
    void submitTheme() {
        QString mode = themeMode();
        QColor accent = themeAccent();
        if (QAbstractButton *checked = modes->checkedButton()) mode = checked->property("maclightMode").toString();
        if (QAbstractButton *checked = accents->checkedButton()) accent = QColor(checked->property("maclightAccent").toString());
        QString failure;
        if (!setThemeAppearance(mode, accent, &failure)) status->setText(failure);
        preview->update();
    }
    QLineEdit *path = nullptr;
    QSlider *transparency = nullptr, *blur = nullptr;
    QLabel *transparencyValue = nullptr, *blurValue = nullptr, *status = nullptr;
    QWidget *preview = nullptr;
    QPushButton *save = nullptr, *apply = nullptr;
    void refresh() {
        draft = backgroundSettings();
        syncThemeControls();
        const QSignalBlocker opacityBlock(transparency), blurBlock(blur);
        transparency->setValue(draft.transparency); blur->setValue(draft.gaussianBlur);
        transparencyValue->setText(QString::number(draft.transparency) + QLatin1Char('%')); blurValue->setText(QString::number(draft.gaussianBlur));
        path->setText(draft.imagePath.isEmpty() ? QStringLiteral("默认外观") : draft.displayName.isEmpty() ? QFileInfo(draft.imagePath).fileName() : draft.displayName);
        path->setToolTip(draft.imagePath);
        status->setText(backgroundBusy() ? QStringLiteral("正在生成预览…") : backgroundError().isEmpty() ? QStringLiteral("预览已更新。透明度越高，图片越淡。") : backgroundError());
        const bool ready = token && !backgroundBusy() && backgroundError().isEmpty(); save->setEnabled(ready); apply->setEnabled(ready); preview->update();
    }
    void submit() {
        QString failure;
        if (!previewBackground(token, draft, &failure)) status->setText(failure);
    }
    void chooseImage() {
        BackgroundFileDialog dialog(this);
        if (!draft.imagePath.isEmpty()) { dialog.setDirectory(QFileInfo(draft.imagePath).absolutePath()); dialog.selectFile(draft.imagePath); }
        if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty()) return;
        draft.imagePath = dialog.selectedFiles().first(); draft.displayName = QFileInfo(draft.imagePath).fileName(); submit();
    }
    bool saveChanges() {
        QString failure;
        if (!applyBackground(token, &failure)) { status->setText(failure); return false; }
        refresh(); status->setText(QStringLiteral("皮肤背景已保存。")); return true;
    }
};

class FooterPlacement final : public QObject {
public:
    FooterPlacement(QDialogButtonBox *box, QWidget *container, QPushButton *skin, QPushButton *import)
        : QObject(container), box(box), container(container), skin(skin), import(import) {
        container->hide(); box->installEventFilter(this);
    }
    void schedule() {
        if (queued) return;
        queued = true;
        QTimer::singleShot(0, this, [this] { queued = false; place(); });
    }
    // 3.7.13：窗口出现前就放好，避免第一帧没有这两个按钮、随后才出现
    void placeNow() { place(); }
protected:
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show || event->type() == QEvent::LayoutRequest) schedule();
        return false;
    }
private:
    QPointer<QDialogButtonBox> box;
    QPointer<QWidget> container;
    QPointer<QPushButton> skin, import;
    bool queued = false;
    void place() {
        if (!box || !container || !skin || !import) return;
        int right = box->contentsRect().right() + 1;
        for (QAbstractButton *button : box->buttons()) if (button->isVisible()) right = qMin(right, button->geometry().left());
        const int left = box->contentsRect().left();
        const int available = right - left - 8;
        const QSize skinSize = skin->sizeHint(), importSize = import->sizeHint();
        const bool both = available >= skinSize.width() + importSize.width() + 6;
        import->setVisible(both);
        const int width = skinSize.width() + (both ? importSize.width() + 6 : 0);
        const int height = qMin(box->height(), qMax(skinSize.height(), importSize.height()));
        if (available < skinSize.width() || height <= 0) { container->hide(); return; }
        container->setGeometry(left, (box->height() - height) / 2, width, height);
        container->show();
    }
};

// 设置「界面」页清理（3.7.3）：外观统一由“外观设置”管理，隐藏会与之冲突的风格、主题、图标包、更多样式链接和窗口透明度；
// Overwolf 已整体移除，隐藏并关闭“显示用户的 Overwolf 图标”。原控件只隐藏不删除，原读取与保存逻辑不变。
void tidyInterfacePage(QWidget *window) {
    auto *page = window->findChild<QWidget *>(QStringLiteral("guiSetupDialog"));
    if (!page || page->property("maclightInterfaceTidied").toBool()) return;
    const auto child = [page](const char *name) { return page->findChild<QWidget *>(QLatin1String(name)); };
    QWidget *tree = child("groupBox_5"), *tray = child("groupBox_3"), *gif = child("groupBox_4");
    if (!tree || !tray || !gif || !child("styleComboBox") || !child("iconPackComboBox")) return;
    page->setProperty("maclightInterfaceTidied", true);
    for (const char *name : {"groupBox_6", "groupBox_7", "groupBox_8", "moreStylesAndIconsLabel", "groupBox"})
        if (QWidget *widget = child(name)) if (widget->parentWidget() == page) widget->hide();
    if (auto *overwolf = page->findChild<QCheckBox *>(QStringLiteral("enableOverwolfIconsCheckBox"))) {
        // 打开时不改值（原客户端关闭窗口时会比较取值，提前改动会弹“未保存修改”）；
        // 在用户按“确定/应用”的瞬间取消勾选，随其他设置一起保存，按“取消”或关闭则不受影响
        overwolf->hide();
        const QPointer<QCheckBox> guarded(overwolf);
        if (auto *buttons = window->findChild<QDialogButtonBox *>()) for (QAbstractButton *button : buttons->buttons()) {
            const QDialogButtonBox::ButtonRole role = buttons->buttonRole(button);
            if (role != QDialogButtonBox::AcceptRole && role != QDialogButtonBox::ApplyRole) continue;
            QObject::connect(button, &QAbstractButton::pressed, overwolf, [guarded] { if (guarded && guarded->isChecked()) guarded->setChecked(false); });
        }
    }
    if (auto *box = page->findChild<QCheckBox *>(QStringLiteral("enableGroupIconsCheckBox"))) box->setText(QStringLiteral("右键菜单中显示群组图标"));
    if (auto *box = page->findChild<QCheckBox *>(QStringLiteral("hideInaccessibleGroupsCheckBox"))) box->setText(QStringLiteral("右键菜单中隐藏无权限的群组"));
    // 左栏清空后重新排成两栏：左侧频道树选项，右侧托盘与动画；原控件对象不变
    QMargins margins(0, 0, 0, 0);
    int spacing = 12;
    if (QLayout *old = page->layout()) { margins = old->contentsMargins(); spacing = qMax(6, old->spacing()); delete old; }
    auto *grid = new QGridLayout(page);
    grid->setContentsMargins(margins);
    grid->setHorizontalSpacing(spacing);
    grid->setVerticalSpacing(spacing);
    grid->addWidget(tree, 0, 0, Qt::AlignTop);
    auto *right = new QVBoxLayout;
    right->setSpacing(spacing);
    right->addWidget(tray);
    right->addWidget(gif);
    grid->addLayout(right, 0, 1, Qt::AlignTop);
    grid->setRowStretch(1, 1);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
}

class SettingsController final : public QObject {
public:
    SettingsController() : QObject(qApp) { setObjectName(QStringLiteral("maclightSettingsController")); qApp->installEventFilter(this); schedule(); }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        // 启动时的 TeamSpeak 5 宣传窗口（SyncOverviewSlides）：显示前即设为不上屏，随后直接关闭，不再弹出
        if ((event->type() == QEvent::Polish || event->type() == QEvent::Show) && watched->isWidgetType()
            && watched->objectName() == QLatin1String("SyncOverviewSlides")) {
            auto *promo = static_cast<QWidget *>(watched);
            if (promo->isWindow()) {
                promo->setAttribute(Qt::WA_DontShowOnScreen, true);
                if (event->type() == QEvent::Show) {
                    const QPointer<QWidget> guarded(promo);
                    QTimer::singleShot(0, this, [guarded] {
                        if (!guarded) return;
                        if (auto *dialog = qobject_cast<QDialog *>(guarded.data())) dialog->reject(); else guarded->close();
                    });
                }
            }
        }
        // 3.7.7 首次引导：本次启动出现过许可协议（即全新客户端）时，在随后弹出的 myTeamSpeak 登录窗口前先打开“导入旧配置”
        if (event->type() == QEvent::Show && watched->isWidgetType() && static_cast<QWidget *>(watched)->isWindow()) {
            if (watched->inherits("LicenseViewer")) licenseShown = true;
            else if (licenseShown && !firstRunGuided && watched->inherits("com::teamspeak::ui::Account_Create_Login_Dialog")) {
                firstRunGuided = true;
                const QPointer<QWidget> login(static_cast<QWidget *>(watched));
                QTimer::singleShot(0, this, [login] { if (login && login->isVisible()) showImport(login, {}, true); });
            }
        }
        // 3.7.13：选项窗口在出现前（Show 事件）就完成整理和底部按钮，不再等到显示之后
        if (event->type() == QEvent::Show && watched->isWidgetType() && watched->inherits("OptionsDialog")) attach();
        switch (event->type()) { case QEvent::Show: case QEvent::Polish: case QEvent::ChildAdded: schedule(); break; default: break; }
        return false;
    }
private:
    bool queued = false;
    bool licenseShown = false;
    bool firstRunGuided = false;
    void schedule() {
        if (queued || QCoreApplication::closingDown()) return;
        queued = true; QTimer::singleShot(0, this, [this] { queued = false; attach(); });
    }
    void attach() {
        for (QWidget *window : QApplication::topLevelWidgets()) if (window->inherits("OptionsDialog")) {
            tidyInterfacePage(window);
            auto *navigation = window->findChild<QListWidget *>(QStringLiteral("ContentsWidget"));
            if (!navigation || navigation->count() != 13) continue;
            QDialogButtonBox *buttons = window->findChild<QDialogButtonBox *>();
            if (!buttons || buttons->findChild<QPushButton *>(QStringLiteral("MacLightSkinSettingsButton"))) continue;
            auto *host = new QWidget(buttons); host->setObjectName(QStringLiteral("MacLightSkinActions"));
            auto *row = new QHBoxLayout(host); row->setContentsMargins(0, 0, 0, 0); row->setSpacing(6);
            auto *skin = new QPushButton(QStringLiteral("外观设置…"), host); skin->setObjectName(QStringLiteral("MacLightSkinSettingsButton"));
            auto *import = new QPushButton(QStringLiteral("导入旧配置…"), host); import->setObjectName(QStringLiteral("MacLightImportConfigButton"));
            // 独立入口不接管原选项窗口的默认按钮及回车行为。
            skin->setAutoDefault(false); import->setAutoDefault(false);
            row->addWidget(skin); row->addWidget(import);
            // 不把新按钮登记到原 buttonBox，避免未知 ButtonRole 进入客户端业务槽。
            auto *placement = new FooterPlacement(buttons, host, skin, import);
            placement->placeNow();
            placement->schedule();
            const QPointer<QWidget> parent(window);
            connect(skin, &QPushButton::clicked, this, [parent] { if (parent) showSkinSettings(parent); });
            connect(import, &QPushButton::clicked, this, [parent] { if (parent) showImport(parent); });
        }
    }
};
QPointer<SettingsController> controller;
}

bool installSettingsAppearance(const std::function<void()> &requestNativeExit) {
    if (!qApp || QThread::currentThread() != qApp->thread()) return false;
    if (requestNativeExit) nativeExit = requestNativeExit;
    if (backgroundSettingsDirectory().isEmpty() && !installBackgroundAppearance()) return false;
    if (!controller) controller = new SettingsController;
    return true;
}
void showSkinSettings(QWidget *parent) {
    if (!qApp || QThread::currentThread() != qApp->thread()) return;
    if (skinDialog) { skinDialog->show(); skinDialog->raise(); skinDialog->activateWindow(); return; }
    if (backgroundSettingsDirectory().isEmpty() && !installBackgroundAppearance()) {
        QMessageBox::warning(parent, QStringLiteral("无法打开外观设置"), QStringLiteral("无法使用皮肤独立用户设置目录。")); return;
    }
    auto *dialog = new BackgroundDialog(parent);
    if (!dialog->hasSession()) { delete dialog; return; }
    skinDialog = dialog; dialog->show();
}
