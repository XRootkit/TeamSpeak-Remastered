#pragma once

#include <QtCore/QString>
#include <QtCore/QRectF>
#include <QtCore/QtGlobal>
#include <QtGui/QImage>
#include <functional>

class QObject;
class QPainter;
class QRect;
class QWidget;

struct BackgroundSettings {
    QString imagePath;
    int transparency = 70;
    int gaussianBlur = 0;
    QString displayName;
};

// 材质层只读快照：图像已完成用户模糊，坐标取原主窗内部内容板，不包含任何控件前景。
struct BackgroundMaterialSource {
    QImage image;
    qreal imageOpacity = 0;
    quint64 revision = 0;
    QRectF contentRect;
};

BackgroundMaterialSource backgroundMaterialSource(QWidget *main);

// 所有接口在 GUI 线程调用。显式目录优先，其次 MACLIGHT_SKIN_SETTINGS_DIR，最后独立用户目录。
// 测试应在进程启动前设置独立 TEMP 环境覆盖，避免读取真实用户背景。
// 用户图片仅进入原频道、资料和聊天内容板的材质采样，不直接铺到窗口外框或独立弹窗。
bool installBackgroundAppearance(const QString &settingsRootOverride = QString());
QString backgroundSettingsDirectory();
BackgroundSettings backgroundSettings();
bool backgroundBusy();
QString backgroundError();
QImage backgroundPreviewImage();

// 原用户行清除旧图标时，局部重绘当前背景；仅原频道树 viewport 及其内部展示控件可调用成功。
bool paintBackgroundUnderlay(QPainter &painter, QWidget *surface, const QRect &bounds);

// 应用后更新取消基线；取消仅撤回尚未应用的预览，不改任何业务配置。
quint64 beginBackgroundEdit();
bool previewBackground(quint64 token, const BackgroundSettings &settings, QString *error = nullptr);
bool applyBackground(quint64 token, QString *error = nullptr);
void cancelBackground(quint64 token);
void watchBackgroundAppearance(QObject *context, const std::function<void()> &changed);
