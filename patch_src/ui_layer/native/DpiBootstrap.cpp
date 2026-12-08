#include "DpiBootstrap.h"
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>
#include <QtWidgets/QLayout>
#include <QtWidgets/private/qwidget_p.h>
#include <QtGui/QFont>
#include <QtGui/QScreen>
#include <QtGui/QWindow>
#include <QtGui/QImage>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtGui/private/qguiapplication_p.h>
#include <QtGui/private/qhighdpiscaling_p.h>
#include <QtGui/private/qscreen_p.h>
#include <QtCore/QMetaObject>
#include <QtCore/QThread>
#include <QtCore/QVariant>
#include <cmath>

namespace {
bool declineDpiInitialization(const QString &reason) {
    qApp->setProperty("maclightNativeDpiReady",false);
    qApp->setProperty("maclightDpiFailureReason",reason);
    return false;
}

bool environmentDisablesScaling(const char *name) {
    bool valid=false;
    const int value=qEnvironmentVariableIntValue(name,&valid);
    return valid && value<1;
}

void refreshScreenCaches(const QList<QScreen *> &screens) {
    // 两个缩放入口不会刷新已创建的 QScreen；显式重算逻辑几何和可用区域。
    for(QScreen *screen:screens) {
        auto *data=static_cast<QScreenPrivate *>(QObjectPrivate::get(screen));
        data->updateHighDpi();
    }
    QGuiApplicationPrivate::resetCachedDevicePixelRatio();
}

void restoreEnvironment(const char *name,const QByteArray &value,bool existed) {
    if(existed) qputenv(name,value);
    else qunsetenv(name);
}

QJsonObject rectangleState(const QRect &rectangle) {
    return {{QStringLiteral("x"),rectangle.x()},{QStringLiteral("y"),rectangle.y()},
        {QStringLiteral("width"),rectangle.width()},{QStringLiteral("height"),rectangle.height()}};
}

qreal configuredGlobalFactor() {
    bool valid=false;
    qreal factor=qEnvironmentVariable("QT_SCALE_FACTOR").toDouble(&valid);
    if(valid && factor>0) return factor;
    if(!qEnvironmentVariableIsSet("QT_SCALE_FACTOR")) {
        const int legacy=qEnvironmentVariableIntValue("QT_DEVICE_PIXEL_RATIO",&valid);
        if(valid && legacy>0) return legacy;
    }
    return 1.0;
}

qreal rawScreenDensity(QPlatformScreen *screen) {
    const QDpi dpi=QPlatformScreen::overrideDpi(screen->logicalDpi());
    return dpi.first/screen->logicalBaseDpi().first;
}

QJsonObject scalingState(const QList<QScreen *> &screens) {
    QJsonArray states;
    qreal maximum=1.0;
    for(QScreen *screen:screens) {
        QPlatformScreen *platform=screen->handle();
        const qreal expected=QHighDpiScaling::factor(platform)*platform->devicePixelRatio();
        maximum=qMax(maximum,expected);
        states.append(QJsonObject{{QStringLiteral("name"),screen->name()},
            {QStringLiteral("screenDpr"),screen->devicePixelRatio()},{QStringLiteral("expectedScreenDpr"),expected},
            {QStringLiteral("unroundedDpiDpr"),rawScreenDensity(platform)*configuredGlobalFactor()*platform->devicePixelRatio()},
            {QStringLiteral("nativeLogicalDpi"),platform->logicalDpi().first},
            {QStringLiteral("effectiveNativeDpi"),QPlatformScreen::overrideDpi(platform->logicalDpi()).first},
            {QStringLiteral("logicalDpi"),screen->logicalDotsPerInchX()},
            {QStringLiteral("cachedGeometry"),rectangleState(screen->geometry())},
            {QStringLiteral("expectedGeometry"),rectangleState(platform->deviceIndependentGeometry())},
            {QStringLiteral("cachedAvailableGeometry"),rectangleState(screen->availableGeometry())},
            {QStringLiteral("nativeGeometry"),rectangleState(platform->geometry())}});
    }
    return {{QStringLiteral("screens"),states},{QStringLiteral("applicationDpr"),qApp->devicePixelRatio()},
        {QStringLiteral("expectedApplicationDpr"),maximum},
        {QStringLiteral("policy"),static_cast<int>(QGuiApplication::highDpiScaleFactorRoundingPolicy())},
        {QStringLiteral("scalingActive"),QHighDpiScaling::isActive()}};
}

bool applyNativeScreenFactor(QScreen *screen) {
    if(!screen || !screen->handle()) return false;
    const qreal density=rawScreenDensity(screen->handle());
    if(!std::isfinite(density) || density<=0) return false;
    // 显式屏因子优先于 Qt 五点十五点二函数内部已经缓存的取整策略。
    QHighDpiScaling::setScreenFactor(screen,density);
    static_cast<QScreenPrivate *>(QObjectPrivate::get(screen))->updateHighDpi();
    QGuiApplicationPrivate::resetCachedDevicePixelRatio();
    return qFuzzyCompare(QHighDpiScaling::factor(screen->handle()),density*configuredGlobalFactor());
}

class ScreenFactorSynchronizer final : public QObject {
public:
    explicit ScreenFactorSynchronizer(QObject *parent) : QObject(parent) {
        setObjectName(QStringLiteral("maclightScreenFactorSynchronizer"));
        for(QScreen *screen:QGuiApplication::screens()) bind(screen);
        connect(qApp,&QGuiApplication::screenAdded,this,[this](QScreen *screen) { bind(screen); synchronize(screen); });
        connect(qApp,&QGuiApplication::primaryScreenChanged,this,[this](QScreen *screen) { synchronize(screen); });
        connect(qApp,&QGuiApplication::screenRemoved,this,[] { QGuiApplicationPrivate::resetCachedDevicePixelRatio(); });
    }
private:
    bool synchronizing=false;
    QSet<QScreen *> bound,notificationPending;

    void bind(QScreen *screen) {
        if(!screen || bound.contains(screen)) return;
        bound.insert(screen);
        connect(screen,&QScreen::logicalDotsPerInchChanged,this,[this,screen] { synchronize(screen); });
        connect(screen,&QScreen::physicalDotsPerInchChanged,this,[this,screen] { synchronize(screen); });
        connect(screen,&QScreen::geometryChanged,this,[this,screen] { synchronize(screen); });
        connect(screen,&QScreen::availableGeometryChanged,this,[this,screen] { synchronize(screen); });
        connect(screen,&QObject::destroyed,this,[this,screen] { bound.remove(screen); notificationPending.remove(screen); });
    }

    void synchronize(QScreen *screen) {
        if(synchronizing || !screen || !screen->handle()) return;
        QScopedValueRollback<bool> guard(synchronizing,true);
        const qreal previousFactor=QHighDpiScaling::factor(screen->handle());
        const QRect previousGeometry=screen->geometry(),previousAvailable=screen->availableGeometry();
        if(!applyNativeScreenFactor(screen)) {
            declineDpiInitialization(QStringLiteral("屏幕变化后的原生缩放比例核验失败。"));
            return;
        }
        qApp->setProperty("maclightDpiLiveState",scalingState(QGuiApplication::screens()).toVariantMap());
        const bool changed=!qFuzzyCompare(previousFactor,QHighDpiScaling::factor(screen->handle()))
            || previousGeometry!=screen->geometry() || previousAvailable!=screen->availableGeometry();
        if(!changed || notificationPending.contains(screen)) return;
        notificationPending.insert(screen);
        const QPointer<QScreen> pendingScreen(screen);
        // 平台事件结束后补发最终屏幕状态；窗口与背缓冲继续使用 Qt 既有通知链。
        QMetaObject::invokeMethod(this,[this,pendingScreen] {
            if(!pendingScreen) return;
            QScreen *screen=pendingScreen;
            notificationPending.remove(screen);
            QScopedValueRollback<bool> notificationGuard(synchronizing,true);
            emit screen->geometryChanged(screen->geometry());
            emit screen->availableGeometryChanged(screen->availableGeometry());
            emit screen->logicalDotsPerInchChanged(screen->logicalDotsPerInch());
            for(QScreen *sibling:screen->virtualSiblings()) emit sibling->virtualGeometryChanged(sibling->virtualGeometry());
        },Qt::QueuedConnection);
    }
};

struct PendingWidget {
    QPointer<QWidget> widget;
    QFont font;
    bool explicitFont;
};

void refreshPendingWidgets(const QList<PendingWidget> &pending) {
    // 公共的绘图设备字体构造器会保留字体属性，同时按新逻辑 DPI 丢弃旧引擎缓存。
    QImage fontDevice(1,1,QImage::Format_ARGB32_Premultiplied);
    const QScreen *primary=QGuiApplication::primaryScreen();
    fontDevice.setDotsPerMeterX(qRound(primary->logicalDotsPerInchX()*1000.0/25.4));
    fontDevice.setDotsPerMeterY(qRound(primary->logicalDotsPerInchY()*1000.0/25.4));
    const QFont applicationFont(QApplication::font(),static_cast<const QPaintDevice *>(&fontDevice));
    // Qt 的字体属性判等忽略 DPI；直接替换固定版本的应用缓存，避免公共 setter 提前返回。
    if(QGuiApplicationPrivate::app_font) *QGuiApplicationPrivate::app_font=applicationFont;
    for(const PendingWidget &entry:pending) {
        QWidget *widget=entry.widget;
        if(!widget) continue;
        // updateFont 无判等短路，保留本地属性掩码，并按新 DPI 派发原生 FontChange 通知。
        QWidgetPrivate::get(widget)->updateFont(QFont(entry.font,static_cast<const QPaintDevice *>(widget)));
        if(!entry.widget) continue;
        widget=entry.widget;
        widget->setAttribute(Qt::WA_SetFont,entry.explicitFont);
        if(widget->layout()) widget->layout()->invalidate();
        widget->updateGeometry();
    }
}
}

bool initializeUiDpi() {
    if(!qApp) return false;
    if(QThread::currentThread()!=qApp->thread()) {
        // 非 GUI 线程只能排队登记拒绝原因，不能触碰 GUI 对象和缩放状态。
        QMetaObject::invokeMethod(qApp,[] {
            if(!qApp->property("maclightDpiInitialized").toBool())
                declineDpiInitialization(QStringLiteral("缩放初始化调用不在界面线程。"));
        },Qt::QueuedConnection);
        return false;
    }
    if(qApp->property("maclightDpiInitialized").toBool()) return qApp->property("maclightNativeDpiReady").toBool();
    qApp->setProperty("maclightDpiInitialized",true);
    qApp->setProperty("maclightNativeDpiReady",false);
    qApp->setProperty("maclightDpiFailureReason",QString());
    const auto startupWidgets=QApplication::allWidgets();
    qApp->setProperty("maclightDpiStartupWidgets",startupWidgets.size());
    qApp->setProperty("maclightDpiStartupWindows",QGuiApplication::allWindows().size());
    qApp->setProperty("maclightDpiQtVersion",QString::fromLatin1(qVersion()));
    if(qstrcmp(qVersion(),"5.15.2")!=0)
        return declineDpiInitialization(QStringLiteral("客户端 Qt 版本不匹配固定的五点十五点二私有接口。"));
    QList<PendingWidget> pending;
    QJsonArray details;
    bool nativeOrVisibleWidget=false;
    for(QWidget *widget:startupWidgets) {
        const bool created=widget->testAttribute(Qt::WA_WState_Created);
        const bool visible=widget->isVisible();
        const bool nativeHandle=widget->internalWinId()!=0 || widget->windowHandle()!=nullptr;
        details.append(QJsonObject{{QStringLiteral("class"),QString::fromLatin1(widget->metaObject()->className())},
            {QStringLiteral("object"),widget->objectName()},{QStringLiteral("created"),created},
            {QStringLiteral("visible"),visible},{QStringLiteral("nativeHandle"),nativeHandle},
            {QStringLiteral("children"),widget->children().size()}});
        nativeOrVisibleWidget=nativeOrVisibleWidget || created || visible || nativeHandle || widget->testAttribute(Qt::WA_Mapped);
        pending.append(PendingWidget{widget,QWidgetPrivate::get(widget)->localFont(),widget->testAttribute(Qt::WA_SetFont)});
    }
    qApp->setProperty("maclightDpiStartupWidgetDetails",details.toVariantList());
    // 主窗口构造中可以已有未显示的控件；有任何原生坐标、映射或可见内容时均拒绝。
    if(nativeOrVisibleWidget || !QGuiApplication::allWindows().isEmpty())
        return declineDpiInitialization(QStringLiteral("启动时已有创建、映射或可见的控件或平台窗口，未切换既有原生坐标系。"));
    if(QCoreApplication::testAttribute(Qt::AA_DisableHighDpiScaling))
        return declineDpiInitialization(QStringLiteral("应用已显式禁用高 DPI 缩放。"));
    if(environmentDisablesScaling("QT_ENABLE_HIGHDPI_SCALING") || environmentDisablesScaling("QT_AUTO_SCREEN_SCALE_FACTOR"))
        return declineDpiInitialization(QStringLiteral("进程环境已显式禁用高 DPI 缩放。"));
    const auto screens=QGuiApplication::screens();
    if(screens.isEmpty()) return declineDpiInitialization(QStringLiteral("尚未发现可用于初始化缩放的屏幕。"));
    for(QScreen *screen:screens) {
        auto *data=static_cast<QScreenPrivate *>(QObjectPrivate::get(screen));
        if(!data || !data->platformScreen || screen->handle()!=data->platformScreen)
            return declineDpiInitialization(QStringLiteral("屏幕平台句柄尚未就绪。"));
    }

    const bool hadEnabled=qEnvironmentVariableIsSet("QT_ENABLE_HIGHDPI_SCALING");
    const bool hadRounding=qEnvironmentVariableIsSet("QT_SCALE_FACTOR_ROUNDING_POLICY");
    const bool hadScreenFactors=qEnvironmentVariableIsSet("QT_SCREEN_SCALE_FACTORS");
    const QByteArray oldEnabled=qgetenv("QT_ENABLE_HIGHDPI_SCALING");
    const QByteArray oldRounding=qgetenv("QT_SCALE_FACTOR_ROUNDING_POLICY");
    const QByteArray oldScreenFactors=qgetenv("QT_SCREEN_SCALE_FACTORS");
    const auto oldPolicy=QGuiApplication::highDpiScaleFactorRoundingPolicy();
    QHash<QScreen *,qreal> originalScreenFactors;
    for(QScreen *screen:screens) originalScreenFactors.insert(screen,QHighDpiScaling::factor(screen->handle())/configuredGlobalFactor());
    qApp->setProperty("maclightDpiPreState",scalingState(screens).toVariantMap());
    // 关闭的是旧自动密度与字体补偿路径；Qt 原生缩放由每屏显式因子激活。
    // 全局 QT_SCALE_FACTOR 继续相乘；不写用户环境、系统环境或磁盘 Qt DLL。
    qputenv("QT_ENABLE_HIGHDPI_SCALING","0");
    qunsetenv("QT_SCREEN_SCALE_FACTORS");
    qputenv("QT_SCALE_FACTOR_ROUNDING_POLICY","PassThrough");
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QHighDpiScaling::initHighDpiScaling();
    QHighDpiScaling::updateHighDpiScaling();
    bool factorsApplied=true;
    for(QScreen *screen:screens) factorsApplied=applyNativeScreenFactor(screen) && factorsApplied;
    refreshScreenCaches(screens);

    bool verified=factorsApplied;
    qreal maximumRatio=1.0;
    QStringList ratios;
    QJsonArray checks;
    for(QScreen *screen:screens) {
        auto *data=static_cast<QScreenPrivate *>(QObjectPrivate::get(screen));
        const qreal factor=QHighDpiScaling::factor(data->platformScreen);
        const qreal expected=factor*data->platformScreen->devicePixelRatio();
        const bool ratioMatches=std::isfinite(expected) && expected>0 && qFuzzyCompare(screen->devicePixelRatio(),expected);
        const bool geometryMatches=screen->geometry()==data->platformScreen->deviceIndependentGeometry();
        const bool availableMatches=screen->availableGeometry()==QHighDpi::fromNative(data->platformScreen->availableGeometry(),factor,screen->geometry().topLeft());
        const bool densityMatches=qFuzzyCompare(factor,rawScreenDensity(data->platformScreen)*configuredGlobalFactor());
        const bool fontDpiMatches=qFuzzyCompare(screen->logicalDotsPerInchX(),data->platformScreen->logicalBaseDpi().first);
        checks.append(QJsonObject{{QStringLiteral("name"),screen->name()},{QStringLiteral("ratioMatches"),ratioMatches},
            {QStringLiteral("geometryMatches"),geometryMatches},{QStringLiteral("availableMatches"),availableMatches},
            {QStringLiteral("unroundedDensityMatches"),densityMatches},{QStringLiteral("fontDpiMatches"),fontDpiMatches}});
        verified=verified && ratioMatches && geometryMatches && availableMatches && densityMatches && fontDpiMatches;
        maximumRatio=qMax(maximumRatio,expected);
        ratios.append(screen->name()+QStringLiteral("：")+QString::number(screen->devicePixelRatio(),'f',3));
    }
    const bool applicationMatches=qFuzzyCompare(qApp->devicePixelRatio(),maximumRatio);
    const bool policyMatches=QGuiApplication::highDpiScaleFactorRoundingPolicy()==Qt::HighDpiScaleFactorRoundingPolicy::PassThrough;
    verified=verified && applicationMatches && policyMatches;
    qApp->setProperty("maclightDpiPostState",scalingState(screens).toVariantMap());
    qApp->setProperty("maclightDpiScreenChecks",checks.toVariantList());
    qApp->setProperty("maclightDpiApplicationCheck",applicationMatches);
    qApp->setProperty("maclightDpiPolicyCheck",policyMatches);
    if(!verified) {
        restoreEnvironment("QT_ENABLE_HIGHDPI_SCALING",oldEnabled,hadEnabled);
        restoreEnvironment("QT_SCALE_FACTOR_ROUNDING_POLICY",oldRounding,hadRounding);
        restoreEnvironment("QT_SCREEN_SCALE_FACTORS",oldScreenFactors,hadScreenFactors);
        QGuiApplication::setHighDpiScaleFactorRoundingPolicy(oldPolicy);
        QHighDpiScaling::initHighDpiScaling();
        QHighDpiScaling::updateHighDpiScaling();
        for(QScreen *screen:screens) QHighDpiScaling::setScreenFactor(screen,originalScreenFactors.value(screen,1.0));
        refreshScreenCaches(screens);
        qApp->setProperty("maclightDpiRollbackState",scalingState(screens).toVariantMap());
        return declineDpiInitialization(QStringLiteral("缩放比例、取整策略或屏幕缓存核验失败，已恢复启动时屏幕倍率并保留诊断。"));
    }
    refreshPendingWidgets(pending);
    new ScreenFactorSynchronizer(qApp);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps,true);
    qApp->setProperty("maclightDpiScreenRatios",ratios);
    qApp->setProperty("maclightDpiApplicationRatio",qApp->devicePixelRatio());
    qApp->setProperty("maclightDpiCachesRefreshed",true);
    qApp->setProperty("maclightDpiPendingWidgetsRefreshed",pending.size());
    qApp->setProperty("maclightDpiMode",QStringLiteral("以原生屏幕密度设置 Qt 显式屏因子，绕过已缓存的自动取整与字体补偿。"));
    qApp->setProperty("maclightNativeDpiReady",true);
    return true;
}
