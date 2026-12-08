#include "BackgroundAppearance.h"
#include "ThemeEngine.h"
#include "FrostedMaterial.h"

#include <QtCore/QBuffer>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLockFile>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QtMath>
#include <QtGui/QImageReader>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QApplication>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStyle>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTextEdit>
#include <QtWidgets/QToolBar>
#include <QtWidgets/QTreeView>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
constexpr qint64 MaxEncodedBytes = 24 * 1024 * 1024;
constexpr qint64 MaxPixels = 16 * 1024 * 1024;
constexpr int MaxDimension = 8192;
constexpr int MaxDecodedEdge = 4096;
const QString StyleBegin = QStringLiteral("/* maclight-background-begin */");
const QString StyleEnd = QStringLiteral("/* maclight-background-end */");
const char SurfaceStyle[] = R"QSS(
/* maclight-background-begin */
QWidget[maclightBackgroundSurface="true"][maclightFrostedReady="true"] { background-color: transparent; }
/* maclight-background-end */
)QSS";

struct Payload {
    QByteArray encoded;
    QImage source;
    QString path;
    QString suffix;
    QByteArray digest;
};
using PayloadPtr = std::shared_ptr<Payload>;
using Generation = std::shared_ptr<std::atomic<quint64>>;

bool guiThread() { return qApp && QThread::currentThread() == qApp->thread(); }
QColor neutralMaterialBase() {
    static const QColor color=[] {
        QFile file(QStringLiteral(":/maclight/theme.json"));
        if(file.open(QIODevice::ReadOnly)) {
            QColor value(QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("colors")).toObject().value(QStringLiteral("surface")).toString());
            if(value.isValid()) { value.setAlpha(255);return value; }
        }
        return QColor(249,250,251);
    }();
    return color;
}
qreal contentCornerRadius(QAbstractScrollArea *area) {
    const QVariant declared=area->property("maclightSurfaceCornerRadius");
    if(declared.isValid()) {
        const qreal value=declared.toDouble();
        if(std::isfinite(value)) return qBound<qreal>(0,value-1,32);
    }
    static const QJsonObject roles=[] {
        QFile file(QStringLiteral(":/maclight/theme.json"));
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("frostedMaterials")).toObject() : QJsonObject();
    }();
    const QString role=area->objectName()==QStringLiteral("ChatLineEdit") ? QStringLiteral("input")
        : area->objectName()==QStringLiteral("InfoFrame") ? QStringLiteral("panel") : QStringLiteral("content");
    const qreal radius=roles.value(role).toObject().value(QStringLiteral("radius")).toDouble(12);
    return std::isfinite(radius) ? qBound<qreal>(0,radius-1,32) : 11;
}
bool sameSettings(const BackgroundSettings &a, const BackgroundSettings &b) {
    return a.imagePath == b.imagePath && a.transparency == b.transparency && a.gaussianBlur == b.gaussianBlur && a.displayName == b.displayName;
}
BackgroundSettings bounded(BackgroundSettings value) {
    value.transparency = qBound(0, value.transparency, 100);
    value.gaussianBlur = qBound(0, value.gaussianBlur, 40);
    value.displayName = value.displayName.left(512);
    return value;
}
QString stripOwnStyle(QString value) {
    int begin;
    while ((begin = value.indexOf(StyleBegin)) >= 0) {
        const int end = value.indexOf(StyleEnd, begin);
        if (end < 0) break;
        int from = begin, to = end + StyleEnd.size();
        if (from > 0 && value[from - 1] == QLatin1Char('\n')) --from;
        if (to < value.size() && value[to] == QLatin1Char('\n')) ++to;
        value.remove(from, to - from);
    }
    return value;
}
bool within(const QString &path, const QString &root) {
    const QString value = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    const QString base = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
#ifdef Q_OS_WIN
    return value.startsWith(base + QLatin1Char('/'), Qt::CaseInsensitive);
#else
    return value.startsWith(base + QLatin1Char('/'));
#endif
}
bool localPath(const QString &path, QString &error) {
    if (!QDir::isAbsolutePath(path)) { error = QStringLiteral("请选择本机上的完整图片路径。"); return false; }
    const QString portable = QDir::fromNativeSeparators(QDir::cleanPath(path));
    if (portable.startsWith(QStringLiteral("//"))) { error = QStringLiteral("仅支持本机路径，不读取网络共享或设备路径。"); return false; }
#ifdef Q_OS_WIN
    if (portable.size() < 3 || portable[1] != QLatin1Char(':') || portable[2] != QLatin1Char('/')) {
        error = QStringLiteral("仅支持本机磁盘上的完整路径。"); return false;
    }
    const QString drive = QDir::toNativeSeparators(portable.left(3));
    if (GetDriveTypeW(reinterpret_cast<const wchar_t *>(drive.utf16())) == DRIVE_REMOTE) {
        error = QStringLiteral("不读取网络驱动器上的图片或皮肤设置。"); return false;
    }
    QString checked = portable.left(3);
    for (const QString &part : portable.mid(3).split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        checked = QDir(checked).filePath(part);
        const QString native = QStringLiteral("\\\\?\\") + QDir::toNativeSeparators(checked);
        const DWORD attributes = GetFileAttributesW(reinterpret_cast<const wchar_t *>(native.utf16()));
        if (attributes == INVALID_FILE_ATTRIBUTES) break;
        // 按路径从根向下检查，防止先跟随目录链接或云占位文件再判断来源。
        if (attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE | 0x00040000u | 0x00400000u)) {
            error = QStringLiteral("仅支持已完整保存在本机的普通文件夹和图片，不读取链接或云占位文件。"); return false;
        }
    }
#endif
    return true;
}
bool ordinarySettingsFile(const QString &path, QString &error) {
    if (!localPath(path, error)) return false;
#ifdef Q_OS_WIN
    const QString native = QStringLiteral("\\\\?\\") + QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
    HANDLE handle = CreateFileW(reinterpret_cast<const wchar_t *>(native.utf16()), FILE_READ_ATTRIBUTES,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD reason = GetLastError();
        if (reason == ERROR_FILE_NOT_FOUND || reason == ERROR_PATH_NOT_FOUND) return true;
        error = QStringLiteral("无法检查皮肤设置文件。"); return false;
    }
    BY_HANDLE_FILE_INFORMATION information{};
    const bool read = GetFileInformationByHandle(handle, &information) != FALSE;
    CloseHandle(handle);
    if (!read || information.nNumberOfLinks != 1 || (information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        error = QStringLiteral("皮肤设置必须是独立的本机普通文件，不能使用链接。"); return false;
    }
#else
    const QFileInfo information(path);
    if (information.isSymLink() || (information.exists() && !information.isFile())) { error = QStringLiteral("皮肤设置必须是普通文件，不能使用链接。"); return false; }
#endif
    return true;
}
QString canonicalDirectory(const QString &path) {
    QString canonical = QFileInfo(path).canonicalFilePath();
#ifdef Q_OS_WIN
    const QString native = QDir::toNativeSeparators(canonical);
    wchar_t expanded[32768]{};
    const DWORD length = GetLongPathNameW(reinterpret_cast<const wchar_t *>(native.utf16()), expanded, 32768);
    if (length > 0 && length < 32768) canonical = QDir::fromNativeSeparators(QString::fromWCharArray(expanded, static_cast<int>(length)));
#endif
    return canonical;
}
bool localFile(const QString &path, QString &resolved, QString &error) {
    if (!localPath(path, error)) return false;
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) { error = QStringLiteral("图片文件不存在或不是普通文件。"); return false; }
    resolved = info.canonicalFilePath();
    return !resolved.isEmpty() && localPath(resolved, error);
}
QString rasterSuffix(const QByteArray &bytes) {
    if (bytes.startsWith(QByteArray::fromHex("89504e470d0a1a0a"))) return QStringLiteral("png");
    if (bytes.size() >= 3 && static_cast<uchar>(bytes[0]) == 0xff && static_cast<uchar>(bytes[1]) == 0xd8 && static_cast<uchar>(bytes[2]) == 0xff) return QStringLiteral("jpg");
    if (bytes.startsWith("GIF87a") || bytes.startsWith("GIF89a")) return QStringLiteral("gif");
    if (bytes.startsWith("BM")) return QStringLiteral("bmp");
    if (bytes.size() >= 12 && bytes.startsWith("RIFF") && bytes.mid(8, 4) == "WEBP") return QStringLiteral("webp");
    return {};
}
PayloadPtr readImage(const QString &path, QString &error) {
    QString resolved;
    if (!localFile(path, resolved, error)) return {};
    QFile file(resolved);
    if (!file.open(QIODevice::ReadOnly)) { error = QStringLiteral("无法读取所选图片。"); return {}; }
    if (file.size() <= 0 || file.size() > MaxEncodedBytes) { error = QStringLiteral("图片文件必须大于零且不超过 24 MiB。"); return {}; }
    QByteArray bytes = file.read(MaxEncodedBytes + 1);
    if (bytes.size() > MaxEncodedBytes || bytes.isEmpty() || !file.atEnd()) { error = QStringLiteral("图片大小超出限制或读取时发生变化。"); return {}; }
    const QString suffix = rasterSuffix(bytes);
    if (suffix.isEmpty()) { error = QStringLiteral("仅支持 PNG、JPEG、WebP、BMP 或 GIF 栅格图片。"); return {}; }
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    const QSize size = reader.size();
    if (!size.isValid() || size.width() > MaxDimension || size.height() > MaxDimension || qint64(size.width()) * size.height() > MaxPixels) {
        error = QStringLiteral("图片尺寸超出限制：单边不超过 8192 像素，总像素不超过 16777216。"); return {};
    }
    if (qMax(size.width(), size.height()) > MaxDecodedEdge) reader.setScaledSize(size.scaled(MaxDecodedEdge, MaxDecodedEdge, Qt::KeepAspectRatio));
    QImage image = reader.read();
    if (image.isNull() || qint64(image.width()) * image.height() > MaxPixels) { error = QStringLiteral("图片损坏或无法安全解码。"); return {}; }
    image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(1);
    auto payload = std::make_shared<Payload>();
    payload->encoded = std::move(bytes); payload->source = std::move(image); payload->path = resolved;
    payload->suffix = suffix; payload->digest = QCryptographicHash::hash(payload->encoded, QCryptographicHash::Sha256).toHex();
    return payload;
}

// 三次滑动盒式卷积近似高斯，计算量不随半径增长；使用预乘 alpha，避免透明边缘黑晕。
bool boxPass(const QImage &input, QImage &output, int radius, bool horizontal, const Generation &generation, quint64 ticket) {
    if (radius <= 0) { output = input; return true; }
    output = QImage(input.size(), QImage::Format_ARGB32_Premultiplied);
    if (output.isNull()) return false;
    const int major = horizontal ? input.height() : input.width();
    const int minor = horizontal ? input.width() : input.height();
    const int diameter = radius * 2 + 1;
    for (int line = 0; line < major; ++line) {
        if ((line & 31) == 0 && generation->load() != ticket) return false;
        std::array<int, 4> sum{};
        const auto value = [&](int index) {
            index = qBound(0, index, minor - 1);
            return horizontal ? reinterpret_cast<const QRgb *>(input.constScanLine(line))[index]
                              : reinterpret_cast<const QRgb *>(input.constScanLine(index))[line];
        };
        const auto add = [&](QRgb pixel, int direction) { sum[0] += direction * qRed(pixel); sum[1] += direction * qGreen(pixel); sum[2] += direction * qBlue(pixel); sum[3] += direction * qAlpha(pixel); };
        for (int index = -radius; index <= radius; ++index) add(value(index), 1);
        for (int index = 0; index < minor; ++index) {
            const QRgb pixel = qRgba((sum[0] + diameter / 2) / diameter, (sum[1] + diameter / 2) / diameter,
                                     (sum[2] + diameter / 2) / diameter, (sum[3] + diameter / 2) / diameter);
            if (horizontal) reinterpret_cast<QRgb *>(output.scanLine(line))[index] = pixel;
            else reinterpret_cast<QRgb *>(output.scanLine(index))[line] = pixel;
            add(value(index - radius), -1); add(value(index + radius + 1), 1);
        }
    }
    return true;
}
QImage gaussianImage(const QImage &source, int amount, const Generation &generation, quint64 ticket) {
    if (amount <= 0) return source;
    const double sigma = (amount + 1) / 2.0;
    int lower = static_cast<int>(std::floor(std::sqrt(4.0 * sigma * sigma + 1.0)));
    if ((lower & 1) == 0) --lower;
    lower = qMax(1, lower);
    const int upper = lower + 2;
    const double numerator = 12 * sigma * sigma - 3 * lower * lower - 12 * lower - 9;
    const int lowCount = qBound(0, qRound(numerator / (-4.0 * lower - 4.0)), 3);
    QImage current = source;
    for (int pass = 0; pass < 3; ++pass) {
        const int radius = ((pass < lowCount ? lower : upper) - 1) / 2;
        QImage horizontal, vertical;
        if (!boxPass(current, horizontal, radius, true, generation, ticket) || !boxPass(horizontal, vertical, radius, false, generation, ticket)) return {};
        current = std::move(vertical);
    }
    return current;
}

class BackgroundController;
bool backgroundTarget(QAbstractScrollArea *area, QWidget *content) {
    if (!area || !content || area->isWindow() || area->window() != content->window()
        || !content->isAncestorOf(area) || area->property("maclightBackgroundOwned").toBool()) return false;
    if(auto *text=qobject_cast<QTextEdit *>(area)) {
        const bool input=area->objectName()==QStringLiteral("ChatLineEdit");
        const bool log=text->isReadOnly() && (area->objectName()==QStringLiteral("ChatTab") || area->inherits("ChatTab"));
        if(input || log) for(QWidget *parent=area->parentWidget();parent && parent!=content;parent=parent->parentWidget())
            if(parent->objectName()==QStringLiteral("MainWindowChatWidget")) return true;
    }
    // B 方案：资料面板已移入右侧资料栏，按所在栏位识别
    if (auto *text = qobject_cast<QTextEdit *>(area)) if (text->isReadOnly() && area->objectName() == QStringLiteral("InfoFrame"))
        for (QWidget *parent = area->parentWidget(); parent && parent != content; parent = parent->parentWidget())
            if (parent->objectName() == QStringLiteral("MacLightInspector")) return true;
    QSplitter *server = nullptr;
    for (QWidget *parent = area->parentWidget(); parent && parent != content; parent = parent->parentWidget()) {
        // 同名嵌套树不属于原生左右面板，不能因离线夹具或插件控件扩大背景范围。
        if (qobject_cast<QAbstractScrollArea *>(parent) && parent->objectName() == area->objectName()) return false;
        if (parent->inherits("ServerView")) { server = qobject_cast<QSplitter *>(parent); break; }
    }
    if (!server || server->count() < 1) return false;
    const bool tree = qobject_cast<QAbstractItemView *>(area) && area->objectName() == QStringLiteral("ServerTreeView");
    auto *info = qobject_cast<QTextEdit *>(area);
    const bool details = info && info->isReadOnly() && area->objectName() == QStringLiteral("InfoFrame");
    QWidget *pane = tree ? server->widget(0) : details ? server->widget(1) : nullptr;
    return pane && (pane == area || pane->isAncestorOf(area));
}
class BackgroundCanvas final : public QWidget {
public:
    BackgroundCanvas(QAbstractScrollArea *area, QWidget *content, BackgroundController *controller);
    ~BackgroundCanvas() override;
    void synchronizeWorkArea();
    QRect windowWorkArea() const;
    bool paintUnderlay(QPainter &painter, QWidget *surface, const QRect &bounds) const;
protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *) override;
private:
    QRegion workArea() const;
    QPainterPath roundedWorkArea() const;
    void synchronizeMaterialPresentation();
    QPointer<QAbstractScrollArea> area;
    QPointer<QWidget> content;
    BackgroundController *controller;
    QColor base;
    // 底色随主题与所在区域变化：频道树=侧栏色、资料=资料栏色、聊天记录=聊天区色、输入框=卡片色
    QColor themedBase() const {
        const ThemeColors &theme = themeColors();
        if (!area) return theme.center;
        if (area->objectName() == QStringLiteral("ServerTreeView")) return theme.side;
        if (area->objectName() == QStringLiteral("InfoFrame")) return theme.inspector;
        if (area->objectName() == QStringLiteral("ChatLineEdit")) return theme.surface;
        return theme.center;
    }
    bool synchronizing = false;
    bool presentationSync = false;
};
struct SurfaceState { QPointer<QWidget> widget; QVariant oldProperty; bool autoFill = false; QString originalStyle;
    QVariant oldManaged,oldMaterial,oldReady;
};
struct Observer { QPointer<QObject> context; std::function<void()> changed; };

class BackgroundController final : public QObject {
public:
    explicit BackgroundController(QString directory) : QObject(qApp), root(std::move(directory)), generation(std::make_shared<std::atomic<quint64>>(0)) {
        setObjectName(QStringLiteral("maclightBackgroundController"));
        worker = new QObject;
        worker->moveToThread(&thread);
        connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
        thread.start();
        qApp->installEventFilter(this);
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
            // 趁原窗口和样式仍完整时撤回背景，禁止退出队列重新附加展示层。
            stopping = true; generation->fetch_add(1); activeToken = 0; busy = false;
            qApp->removeEventFilter(this);
            qApp->setProperty("maclightBackgroundBusy", false);
            qApp->setProperty("maclightBackgroundActive", false);
            restoreSurfaces(); observers.clear();
            thread.quit(); thread.wait();
        });
        load();scheduleRefresh();
    }
    ~BackgroundController() override {
        stopping = true; generation->fetch_add(1); thread.quit(); thread.wait();
        // QApplication 析构时样式可能已销毁，窗口子对象交原父级清理。
        if (QCoreApplication::closingDown()) { surfaces.clear(); canvases.clear(); }
        else { qApp->removeEventFilter(this); restoreSurfaces(); }
    }
    QString root;
    BackgroundSettings committed, desired;
    PayloadPtr payload, committedPayload;
    QImage image, committedImage;
    quint64 materialRevision=0;
    qint64 materialImageKey=-1;
    qreal materialOpacity=-1;
    bool busy = false, stopping = false;
    QString error;
    quint64 activeToken = 0, nextToken = 0;
    std::vector<Observer> observers;

    bool visible() const { return !stopping && !desired.imagePath.isEmpty() && !image.isNull() && desired.transparency < 100; }
    void updateMaterialRevision() {
        const qint64 key=visible() ? image.cacheKey() : 0;
        const qreal opacity=visible() ? (100-desired.transparency)/100.0 : 0;
        if(key!=materialImageKey || opacity!=materialOpacity) { materialImageKey=key;materialOpacity=opacity;++materialRevision; }
    }
    QRect workBounds(QWidget *window) const {
        QRect bounds;
        for (const auto &canvas : canvases) if (canvas && canvas->window() == window) bounds = bounds.united(canvas->windowWorkArea());
        return bounds;
    }
    BackgroundCanvas *canvasFor(QAbstractScrollArea *area) const { return canvases.value(area); }
    void paint(QPainter &painter, const QRect &bounds, const QColor &base) const {
        if (bounds.isEmpty()) return;
        painter.save();
        // 铺满算法会让图像超出目标矩形，必须在最终绘制设备上再硬裁切一次。
        painter.setClipRect(bounds, Qt::IntersectClip);
        painter.fillRect(bounds, base);
        if (!visible()) { painter.restore(); return; }
        const QSizeF sourceSize = image.size();
        const qreal factor = qMax(bounds.width() / sourceSize.width(), bounds.height() / sourceSize.height());
        const QSizeF covered(sourceSize.width() * factor, sourceSize.height() * factor);
        const QPointF center = QRectF(bounds).center();
        const QRectF target(center.x() - covered.width() / 2, center.y() - covered.height() / 2, covered.width(), covered.height());
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.setOpacity((100 - desired.transparency) / 100.0);
        painter.drawImage(target, image);
        // 图片上再覆盖一层主题底色作为暗化层，保证深色/浅色主题下的文字始终可读
        painter.setOpacity(1);
        QColor scrim = base; scrim.setAlpha(90);
        painter.fillRect(bounds, scrim);
        painter.restore();
    }
    void notify() {
        if (stopping) return;
        updateMaterialRevision();
        qApp->setProperty("maclightBackgroundBusy", busy);
        qApp->setProperty("maclightBackgroundActive", visible());
        const auto copy = observers;
        for (const auto &observer : copy) if (observer.context && observer.changed) observer.changed();
        observers.erase(std::remove_if(observers.begin(), observers.end(), [](const Observer &observer) { return observer.context.isNull(); }), observers.end());
        scheduleRefresh();
    }
    void request(BackgroundSettings value) {
        if (stopping) return;
        value = bounded(value);
        if (value.imagePath.isEmpty()) {
            generation->fetch_add(1); desired = value; payload.reset(); image = {}; busy = false; error.clear(); notify(); return;
        }
        const bool reuse = payload && (value.imagePath == payload->path || value.imagePath == readyPath);
        if (reuse && value.gaussianBlur == readyBlur && !image.isNull()) { generation->fetch_add(1); desired = value; error.clear(); busy = false; notify(); return; }
        desired = value; busy = true; error.clear();
        const quint64 ticket = generation->fetch_add(1) + 1;
        const Generation sequence = generation;
        const PayloadPtr cached = reuse ? payload : PayloadPtr();
        notify();
        QMetaObject::invokeMethod(worker, [this, sequence, ticket, value, cached] {
            if (sequence->load() != ticket) return;
            QString failure;
            const PayloadPtr result = cached ? cached : readImage(value.imagePath, failure);
            if (sequence->load() != ticket) return;
            QImage prepared;
            if (result) prepared = gaussianImage(result->source, value.gaussianBlur, sequence, ticket);
            if (sequence->load() != ticket) return;
            if (result && prepared.isNull()) failure = QStringLiteral("无法为图片生成背景预览。");
            QMetaObject::invokeMethod(this, [this, ticket, result, prepared, failure, value] {
                if (stopping || generation->load() != ticket) return;
                busy = false; error = failure;
                if (result && !prepared.isNull()) {
                    payload = result; image = prepared; readyBlur = value.gaussianBlur; readyPath = value.imagePath;
                    if (!activeToken && sameSettings(desired, committed)) { committedPayload = payload; committedImage = image; }
                }
                notify();
            }, Qt::QueuedConnection);
        }, Qt::QueuedConnection);
    }
    bool save(QString &failure) {
        if (stopping) { failure = QStringLiteral("客户端正在退出，未保存新的背景设置。"); return false; }
        if (busy) { failure = QStringLiteral("图片仍在处理，请稍候再应用。"); return false; }
        if (!error.isEmpty() || (!desired.imagePath.isEmpty() && (!payload || image.isNull()))) { failure = error.isEmpty() ? QStringLiteral("尚未生成有效的背景预览。") : error; return false; }
        if (!localPath(root, failure)) return false;
        const QString settingsPath = QDir(root).filePath(QStringLiteral("background.json"));
        if (!ordinarySettingsFile(settingsPath, failure)) return false;
        if (QFileInfo::exists(settingsPath) && !QFileInfo(settingsPath).isFile()) { failure = QStringLiteral("皮肤设置路径不是普通文件。"); return false; }
        QDir directory(root);
        if (!directory.exists() && !QDir().mkpath(root)) { failure = QStringLiteral("无法创建皮肤独立设置目录。"); return false; }
        QLockFile lock(directory.filePath(QStringLiteral("background.lock")));
        lock.setStaleLockTime(30000);
        if (!lock.tryLock(0)) { failure = QStringLiteral("另一个皮肤设置窗口正在保存，请稍后重试。"); return false; }
        QString relative, target;
        bool created = false;
        if (!desired.imagePath.isEmpty()) {
            relative = QStringLiteral("backgrounds/") + QString::fromLatin1(payload->digest) + QLatin1Char('.') + payload->suffix;
            target = directory.filePath(relative);
            if (!localPath(target, failure)) return false;
            if (!within(target, root) || !directory.mkpath(QStringLiteral("backgrounds"))) { failure = QStringLiteral("无法创建皮肤背景缓存目录。"); return false; }
            if (QFileInfo::exists(target)) {
                QFile existing(target);
                if (!existing.open(QIODevice::ReadOnly) || existing.size() != payload->encoded.size() || QCryptographicHash::hash(existing.read(MaxEncodedBytes + 1), QCryptographicHash::Sha256).toHex() != payload->digest) {
                    failure = QStringLiteral("背景缓存内容发生变化，未覆盖已有文件。"); return false;
                }
            } else {
                QSaveFile output(target);
                if (!output.open(QIODevice::WriteOnly) || output.write(payload->encoded) != payload->encoded.size() || !output.commit()) { failure = QStringLiteral("无法安全保存背景图片。"); return false; }
                created = true;
            }
        }
        const QJsonObject settings{{QStringLiteral("schemaVersion"), 1}, {QStringLiteral("imageFile"), relative},
                                   {QStringLiteral("transparency"), desired.transparency}, {QStringLiteral("gaussianBlur"), desired.gaussianBlur},
                                   {QStringLiteral("displayName"), desired.displayName}};
        const QByteArray bytes = QJsonDocument(settings).toJson(QJsonDocument::Compact);
        QSaveFile output(settingsPath);
        if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit()) {
            if (created) QFile::remove(target);
            failure = QStringLiteral("无法原子保存皮肤设置，原设置保持不变。"); return false;
        }
        const QString previous = committed.imagePath;
        if (payload && !target.isEmpty()) { payload = std::make_shared<Payload>(*payload); payload->path = target; }
        desired.imagePath = target; readyPath = target; committed = desired; committedPayload = payload; committedImage = image;
        if (!previous.isEmpty() && previous != target && managedImage(previous)) QFile::remove(previous);
        notify(); return true;
    }
    void cancel() {
        if (stopping) return;
        generation->fetch_add(1); activeToken = 0; busy = false; error.clear(); desired = committed;
        payload = committedPayload; image = committedImage; readyBlur = committed.gaussianBlur; readyPath = committed.imagePath;
        if (!desired.imagePath.isEmpty() && image.isNull()) request(desired); else notify();
    }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (stopping) return false;
        if (watched->property("maclightBackgroundOwned").toBool()) return false;
        if (event->type() == QEvent::Resize || event->type() == QEvent::Move
            || event->type() == QEvent::ContentsRectChange || event->type() == QEvent::Hide) {
            // 原容器几何已经更新时立即移动已有画布，不等排队刷新留下越界旧像素。
            for (const auto &canvas : canvases) if (canvas) canvas->synchronizeWorkArea();
        }
        switch (event->type()) {
        case QEvent::Show: case QEvent::Hide: case QEvent::Polish: case QEvent::ChildAdded: case QEvent::Resize: case QEvent::Move:
        case QEvent::ContentsRectChange:
        case QEvent::ParentChange: case QEvent::LayoutRequest:
        case QEvent::StyleChange: case QEvent::PaletteChange: case QEvent::ScreenChangeInternal:
            if (visible() || frostedMaterialEnabled() || !canvases.isEmpty()) scheduleRefresh(); break;
        default: break;
        }
        return false;
    }
private:
    QObject *worker = nullptr;
    QThread thread;
    Generation generation;
    int readyBlur = 0;
    QString readyPath;
    bool refreshQueued = false, refreshing = false;
    QVector<SurfaceState> surfaces;
    QHash<QAbstractScrollArea *, QPointer<BackgroundCanvas>> canvases;
    QHash<QWidget *,QRectF> materialGeometries;

    bool managedImage(const QString &path) const {
        const QString relative = QDir(root).relativeFilePath(path);
        static const QRegularExpression allowed(QStringLiteral("^backgrounds/[0-9a-f]{64}\\.(png|jpg|webp|bmp|gif)$"));
        return within(path, root) && allowed.match(relative).hasMatch();
    }
    void load() {
        const QString settingsPath = QDir(root).filePath(QStringLiteral("background.json"));
        if (!ordinarySettingsFile(settingsPath, error)) return;
        QFile file(settingsPath);
        if (!file.exists()) return;
        if (!QFileInfo(settingsPath).isFile() || !file.open(QIODevice::ReadOnly) || file.size() > 16384) { error = QStringLiteral("皮肤背景设置无法读取，当前使用默认外观。"); return; }
        const QByteArray bytes = file.read(16385);
        if (bytes.size() > 16384 || !file.atEnd() || file.error() != QFileDevice::NoError) { error = QStringLiteral("皮肤背景设置读取时超出限制或发生变化。"); return; }
        QJsonParseError parse;
        const QJsonDocument json = QJsonDocument::fromJson(bytes, &parse);
        if (parse.error != QJsonParseError::NoError || !json.isObject() || json.object().value(QStringLiteral("schemaVersion")).toInt() != 1) { error = QStringLiteral("皮肤背景设置格式无效，当前使用默认外观。"); return; }
        const QJsonObject object = json.object();
        const QString relative = object.value(QStringLiteral("imageFile")).toString();
        BackgroundSettings settings;
        settings.transparency = object.value(QStringLiteral("transparency")).toInt(70);
        settings.gaussianBlur = object.value(QStringLiteral("gaussianBlur")).toInt(0);
        settings.displayName = object.value(QStringLiteral("displayName")).toString().left(512);
        if (!relative.isEmpty()) {
            const QString path = QDir(root).filePath(relative);
            if (!managedImage(path)) { error = QStringLiteral("皮肤背景路径无效，当前使用默认外观。"); return; }
            settings.imagePath = path;
        }
        committed = bounded(settings); desired = committed;
        if (!desired.imagePath.isEmpty()) request(desired);
    }
    static QList<QWidget *> contentRoots() {
        QList<QWidget *> roots;
        for (QWidget *window : QApplication::topLevelWidgets()) {
            auto *main = qobject_cast<QMainWindow *>(window);
            // 只锚定客户端原主窗口的内容板；独立对话框和窗口装饰不进入背景作用域。
            if (!main || !main->inherits("MainWindow")) continue;
            QWidget *content = main->centralWidget();
            if (content && !content->isWindow() && !content->property("maclightBackgroundOwned").toBool()) roots.append(content);
        }
        return roots;
    }
    void scheduleRefresh() {
        if (stopping || refreshQueued || QCoreApplication::closingDown()) return;
        refreshQueued = true;
        QTimer::singleShot(0, this, [this] { refreshQueued = false; if (!stopping) refresh(); });
    }
    static void restoreSurface(const SurfaceState &state) {
        if (state.widget) {
            state.widget->setProperty("maclightBackgroundSurface", state.oldProperty);
            state.widget->setProperty("maclightFrostedBackdropManaged",state.oldManaged);
            state.widget->setProperty("maclightFrostedMaterial",state.oldMaterial);
            state.widget->setProperty("maclightFrostedReady",state.oldReady);
            QString style = stripOwnStyle(state.widget->styleSheet());
            if (style.trimmed() == state.originalStyle.trimmed()) style = state.originalStyle;
            if (state.widget->styleSheet() != style) state.widget->setStyleSheet(style);
            state.widget->setAutoFillBackground(state.autoFill);
        }
    }
    void restoreSurfaces() {
        for (const auto &state : surfaces) restoreSurface(state);
        surfaces.clear();
        materialGeometries.clear();
        const auto copy = canvases; canvases.clear();
        for (const auto &canvas : copy) if (canvas) delete canvas;
    }
    void refresh() {
        if (stopping || refreshing) return;
        refreshing = true;
        if (!visible() && !frostedMaterialEnabled()) { restoreSurfaces(); refreshing = false; return; }
        const QList<QWidget *> roots = contentRoots();
        QSet<QWidget *> eligible;
        QHash<QAbstractScrollArea *, QWidget *> targets;
        for (QWidget *content : roots) {
            for (QAbstractScrollArea *area : content->findChildren<QAbstractScrollArea *>()) if (backgroundTarget(area, content)) {
                targets.insert(area, content);
                eligible.insert(area);
                eligible.insert(area->viewport());
            }
        }
        // 分离页或更换内容板后，立即撤回已离开主内容区域的局部透明属性。
        for (int i = surfaces.size() - 1; i >= 0; --i) if (!surfaces[i].widget || !eligible.contains(surfaces[i].widget)) {
            restoreSurface(surfaces[i]); surfaces.removeAt(i);
        }
        for (auto it = canvases.begin(); it != canvases.end();) {
            if (!targets.contains(it.key()) || !it.value()) { const auto canvas = it.value(); it = canvases.erase(it); if (canvas) delete canvas; }
            else ++it;
        }
        for (auto it = targets.cbegin(); it != targets.cend(); ++it) {
            QAbstractScrollArea *area = it.key();
            if (!canvases.value(area)) {
                // 仅挂在原滚动区域内部，置于原 viewport 后方；不进入分割器或任何原生布局。
                canvases.insert(area, new BackgroundCanvas(area, it.value(), this));
                connect(area, &QObject::destroyed, this, [this, area] {
                    const auto canvas = canvases.take(area); if (canvas) delete canvas;
                });
            }
            BackgroundCanvas *canvas = canvases.value(area);
            canvas->synchronizeWorkArea();
        }
        for (QWidget *widget : eligible) {
                const auto found = std::find_if(surfaces.begin(), surfaces.end(), [widget](const SurfaceState &state) { return state.widget == widget; });
                if (found == surfaces.end()) surfaces.append({widget, widget->property("maclightBackgroundSurface"), widget->autoFillBackground(), widget->styleSheet(),
                    widget->property("maclightFrostedBackdropManaged"),widget->property("maclightFrostedMaterial"),widget->property("maclightFrostedReady")});
                if (!widget->property("maclightBackgroundSurface").toBool()) widget->setProperty("maclightBackgroundSurface", true);
                if (!widget->property("maclightFrostedBackdropManaged").toBool()) widget->setProperty("maclightFrostedBackdropManaged",true);
                // 保留其他展示模块的 sidecar 顺序，避免双方因 StyleChange 不断把自己的块移到末尾。
                if (!widget->styleSheet().contains(StyleBegin) || !widget->styleSheet().contains(StyleEnd)) widget->setStyleSheet(widget->styleSheet() + QString::fromUtf8(SurfaceStyle));
                if (widget->autoFillBackground()) widget->setAutoFillBackground(false);
        }
        for(const auto &canvas:canvases) if(canvas) canvas->synchronizeWorkArea();
        for(QWidget *content:roots) {
            QWidget *main=content->window();
            const QRectF rectangle=backgroundMaterialSource(main).contentRect;
            if(materialGeometries.value(main)!=rectangle) { materialGeometries.insert(main,rectangle);invalidateFrostedSource(); }
        }
        refreshing = false;
    }
};
QPointer<BackgroundController> controller;

BackgroundCanvas::BackgroundCanvas(QAbstractScrollArea *view, QWidget *body, BackgroundController *value) : QWidget(view), area(view), content(body), controller(value), base(neutralMaterialBase()) {
    setObjectName(QStringLiteral("maclightBackgroundCanvas")); setProperty("maclightBackgroundOwned", true);
    setAttribute(Qt::WA_TransparentForMouseEvents); setAttribute(Qt::WA_NoSystemBackground); setFocusPolicy(Qt::NoFocus);
    if (base.alpha() == 0) base = QColor(241, 242, 244);
}
BackgroundCanvas::~BackgroundCanvas() { detachFrostedSurface(this); }
bool BackgroundCanvas::event(QEvent *event) {
    const bool result=QWidget::event(event);
    if(event->type()==QEvent::DynamicPropertyChange && controller && !controller->stopping && !QCoreApplication::closingDown()) {
        const QByteArray name=static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName();
        // 不在 Qt 样式内部属性更新时回头重算父控件样式，避免嵌套进入样式缓存。
        if(name==QByteArrayLiteral("maclightFrostedMaterial") || name==QByteArrayLiteral("maclightFrostedReady")) synchronizeMaterialPresentation();
    }
    return result;
}
void BackgroundCanvas::synchronizeMaterialPresentation() {
    if(presentationSync || !area || !area->viewport() || !controller || controller->stopping
        || !area->property("maclightFrostedBackdropManaged").toBool()) return;
    QScopedValueRollback<bool> guard(presentationSync,true);
    const bool material=property("maclightFrostedMaterial").toBool();
    const bool ready=material && property("maclightFrostedReady").toBool() && !frostedMaterialImage(this).isNull();
    for(QWidget *widget:{static_cast<QWidget *>(area.data()),area->viewport()}) {
        bool changed=false;
        if(widget->property("maclightFrostedMaterial").toBool()!=material) { widget->setProperty("maclightFrostedMaterial",material);changed=true; }
        if(widget->property("maclightFrostedReady").toBool()!=ready) { widget->setProperty("maclightFrostedReady",ready);changed=true; }
        if(changed) { widget->style()->unpolish(widget);widget->style()->polish(widget);widget->update(); }
    }
}
QRegion BackgroundCanvas::workArea() const {
    auto *main = qobject_cast<QMainWindow *>(window());
    if (!area || !content || !main || main->centralWidget() != content || !backgroundTarget(area, content)
        || !area->isVisibleTo(main) || !area->viewport() || !area->viewport()->isVisibleTo(main)) return {};
    // 保留原一像素卡片边线，图片延伸到其内缘；原 padding 只控制文字位置，不留下白色底条。
    QRegion region(area->rect().adjusted(1, 1, -1, -1));
    for (QScrollBar *bar : {area->horizontalScrollBar(), area->verticalScrollBar()}) if (bar && bar->isVisibleTo(area)) {
        QWidget *container = bar->parentWidget();
        if (container && container != area) region -= QRect(container->mapTo(area, QPoint()), container->size());
        else region -= QRect(bar->mapTo(area, QPoint()), bar->size());
    }
    if (auto *tree = qobject_cast<QTreeView *>(area.data())) if (tree->header() && tree->header()->isVisibleTo(area))
        region -= QRect(tree->header()->mapTo(area, QPoint()), tree->header()->size());
    if (QWidget *corner = area->cornerWidget()) if (corner->isVisibleTo(area))
        region -= QRect(corner->mapTo(area, QPoint()), corner->size());
    return region;
}
QPainterPath BackgroundCanvas::roundedWorkArea() const {
    QPainterPath path;
    if (!area || workArea().isEmpty()) return path;
    // 与既有八像素卡片圆角同心；只用原生抗锯齿覆盖率过渡，不增加发光或模糊效果。
    const qreal radius=contentCornerRadius(area);
    path.addRoundedRect(QRectF(area->rect()).adjusted(1, 1, -1, -1),radius,radius);
    return path;
}
QRect BackgroundCanvas::windowWorkArea() const {
    const QRect local = workArea().boundingRect();
    return local.isEmpty() || !area ? QRect() : QRect(area->mapTo(window(), local.topLeft()), local.size());
}
void BackgroundCanvas::synchronizeWorkArea() {
    if (QCoreApplication::closingDown() || !controller || controller->stopping || synchronizing) return;
    QScopedValueRollback<bool> guard(synchronizing, true);
    const QRect previous = geometry();
    const QRegion desiredRegion = workArea();
    const QRect desired = desiredRegion.boundingRect();
    if (desired.isEmpty()) hide();
    else {
        if (geometry() != desired) setGeometry(desired);
        const QRegion region = desiredRegion.translated(-desired.topLeft());
        if (mask() != region) setMask(region);
        const FrostedRole role=area->objectName()==QStringLiteral("ChatLineEdit") ? FrostedRole::Input
            : area->objectName()==QStringLiteral("InfoFrame") ? FrostedRole::Panel : FrostedRole::Content;
        if(!property("maclightFrostedMaterial").toBool()) attachFrostedSurface(this,role,content->window());
        setFrostedSurfaceBounds(this,QRectF(rect()));
        synchronizeMaterialPresentation();
        lower(); show(); update();
    }
    // 画布换位后让原父窗口重绘旧区域，避免复用的窗口缓存留下照片残影。
    if (previous != desired && parentWidget()) parentWidget()->update(previous.united(desired));
}
void BackgroundCanvas::paintEvent(QPaintEvent *) {
    if (QCoreApplication::closingDown() || !controller || controller->stopping) return;
    const QRegion current = workArea().translated(-pos());
    if (current.isEmpty()) return;
    const qreal dpr = devicePixelRatioF();
    const QSize pixels(qMax(1, qCeil(width() * dpr)), qMax(1, qCeil(height() * dpr)));
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(dpr); image.fill(Qt::transparent);
    {
        QPainter layer(&image);
        // 两侧共用主窗口坐标中的同一铺图范围，再各自裁切，避免左右重复缩放图片。
        if(!paintFrostedMaterial(layer,this,QRectF(rect()))) {
            // 毛玻璃关闭时直接铺用户图片；各区域共用主窗口坐标中的同一铺图范围，图片在栏位之间连续
            layer.translate(-mapTo(window(), QPoint()));
            controller->paint(layer, controller->workBounds(window()), themedBase());
        }
    }
    QImage alpha(pixels, QImage::Format_ARGB32_Premultiplied);
    alpha.setDevicePixelRatio(dpr); alpha.fill(Qt::transparent);
    {
        QPainter mask(&alpha);
        mask.setRenderHint(QPainter::Antialiasing); mask.setPen(Qt::NoPen); mask.setBrush(Qt::white);
        mask.translate(-pos()); mask.drawPath(roundedWorkArea());
    }
    {
        QPainter layer(&image);
        layer.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        layer.drawImage(QPoint(), alpha);
    }
    QPainter painter(this);
    painter.setClipRegion(current.intersected(rect()), Qt::IntersectClip);
    painter.drawImage(QPoint(), image);
}
bool BackgroundCanvas::paintUnderlay(QPainter &painter, QWidget *surface, const QRect &bounds) const {
    if (!controller || controller->stopping || !area || !surface || !area->viewport()
        || (surface != area->viewport() && !area->viewport()->isAncestorOf(surface))
        || surface->window() != window() || !surface->isVisibleTo(area)
        || area->objectName() != QStringLiteral("ServerTreeView") || !isVisible() || workArea().isEmpty()) return false;
    const QPoint origin = surface->mapFrom(area, QPoint());
    QRegion clip(bounds.intersected(surface->rect()));
    clip &= workArea().translated(origin);
    // 嵌套展示层也必须留在原 viewport 和每级父控件的实际边界内，不能借局部重绘越过卡片。
    for (QWidget *parent = surface->parentWidget(); parent && parent != area; parent = parent->parentWidget()) {
        QRegion parentRegion(parent->rect());
        if (!parent->mask().isEmpty()) parentRegion &= parent->mask();
        clip &= parentRegion.translated(surface->mapFrom(parent, QPoint()));
    }
    if (clip.isEmpty()) return false;
    painter.save();
    painter.setClipRegion(clip, Qt::IntersectClip);
    QTransform offset;
    offset.translate(origin.x(), origin.y());
    painter.setClipPath(offset.map(roundedWorkArea()), Qt::IntersectClip);
    const QPoint canvasOrigin=surface->mapFrom(area.data(),pos());
    painter.translate(canvasOrigin);
    const QRectF materialClip=QRectF(bounds.translated(-canvasOrigin));
    if(!paintFrostedMaterial(painter,const_cast<BackgroundCanvas *>(this),materialClip)) {
        painter.setClipRect(materialClip, Qt::IntersectClip);
        painter.translate(-mapTo(window(), QPoint()));
        controller->paint(painter, controller->workBounds(window()), themedBase());
    }
    painter.restore();
    return true;
}
bool validToken(quint64 token, QString *error) {
    if (!guiThread() || !controller || controller->stopping || !token || controller->activeToken != token) { if (error) *error = QStringLiteral("背景设置会话已经结束，请重新打开皮肤设置。"); return false; }
    return true;
}
}

bool installBackgroundAppearance(const QString &settingsRootOverride) {
    if (!guiThread()) return false;
    if (controller) return settingsRootOverride.isEmpty() || QDir::cleanPath(settingsRootOverride) == controller->root;
    QString root = settingsRootOverride;
    if (root.isEmpty()) root = qEnvironmentVariable("MACLIGHT_SKIN_SETTINGS_DIR");
    if (root.isEmpty()) root = QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)).filePath(QStringLiteral("MacLightSkin"));
    if (!QDir::isAbsolutePath(root)) return false;
    root = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    QString failure;
    if (!localPath(root, failure)) return false;
    // 同时规范已存在的祖先，避免 Windows 短路径或大小写别名绕过客户端目录边界。
    QString ancestor = root;
    QStringList missing;
    while (!QFileInfo::exists(ancestor)) {
        const QFileInfo info(ancestor);
        const QString parent = info.absolutePath();
        if (parent == ancestor) break;
        missing.prepend(info.fileName()); ancestor = parent;
    }
    const QString canonicalAncestor = canonicalDirectory(ancestor);
    if (canonicalAncestor.isEmpty()) return false;
    root = canonicalAncestor;
    for (const QString &part : missing) root = QDir(root).filePath(part);
    QString applicationRoot = canonicalDirectory(QCoreApplication::applicationDirPath());
    if (applicationRoot.isEmpty()) applicationRoot = QCoreApplication::applicationDirPath();
#ifdef Q_OS_WIN
    const bool sameRoot = root.compare(applicationRoot, Qt::CaseInsensitive) == 0;
#else
    const bool sameRoot = root == applicationRoot;
#endif
    if (sameRoot || within(root, applicationRoot)) return false;
    controller = new BackgroundController(root); return true;
}
QString backgroundSettingsDirectory() { return controller ? controller->root : QString(); }
BackgroundSettings backgroundSettings() { return controller ? controller->desired : BackgroundSettings(); }
bool backgroundBusy() { return controller && controller->busy; }
QString backgroundError() { return controller ? controller->error : QStringLiteral("皮肤背景尚未初始化。"); }
QImage backgroundPreviewImage() { return controller ? controller->image : QImage(); }
BackgroundMaterialSource backgroundMaterialSource(QWidget *main) {
    BackgroundMaterialSource result;
    if(!guiThread() || QCoreApplication::closingDown() || !controller || controller->stopping) return result;
    auto *window=qobject_cast<QMainWindow *>(main);
    QWidget *content=window && window->inherits("MainWindow") ? window->centralWidget() : nullptr;
    if(!content) return result;
    controller->updateMaterialRevision();result.revision=controller->materialRevision;
    if(controller->visible()) { result.image=controller->image;result.imageOpacity=(100-controller->desired.transparency)/100.0; }
    QRectF bounds;
    for(QAbstractScrollArea *area:content->findChildren<QAbstractScrollArea *>()) if(backgroundTarget(area,content) && area->isVisibleTo(main)) {
        const QRect inner=area->rect().adjusted(1,1,-1,-1);
        if(!inner.isEmpty()) bounds=bounds.united(QRectF(QPointF(area->mapTo(main,inner.topLeft())),QSizeF(inner.size())));
    }
    result.contentRect=bounds;return result;
}
bool paintBackgroundUnderlay(QPainter &painter, QWidget *surface, const QRect &bounds) {
    if (!guiThread() || QCoreApplication::closingDown() || !controller || controller->stopping || !surface || bounds.isEmpty()) return false;
    for (QWidget *parent = surface; parent; parent = parent->parentWidget()) {
        auto *area = qobject_cast<QAbstractScrollArea *>(parent);
        BackgroundCanvas *canvas = area ? controller->canvasFor(area) : nullptr;
        if (canvas && canvas->paintUnderlay(painter, surface, bounds)) return true;
    }
    return false;
}
quint64 beginBackgroundEdit() {
    if (!guiThread() || !controller || controller->stopping || controller->activeToken) return 0;
    controller->activeToken = ++controller->nextToken; return controller->activeToken;
}
bool previewBackground(quint64 token, const BackgroundSettings &settings, QString *error) {
    if (!validToken(token, error)) return false;
    controller->request(settings); return true;
}
bool applyBackground(quint64 token, QString *error) {
    if (!validToken(token, error)) return false;
    QString failure; const bool result = controller->save(failure); if (error) *error = failure; return result;
}
void cancelBackground(quint64 token) { if (validToken(token, nullptr)) controller->cancel(); }
void watchBackgroundAppearance(QObject *context, const std::function<void()> &changed) {
    if (guiThread() && controller && !controller->stopping && context && changed) controller->observers.push_back({context, changed});
}
