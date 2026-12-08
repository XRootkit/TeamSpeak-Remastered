#include "FrostedMaterial.h"
#include "FrostedRasterizer.h"
#include "FrostedMotion.h"
#include "BackgroundAppearance.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <QtCore/QCryptographicHash>
#include <QtCore/QEvent>
#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QtMath>
#include <QtGui/QPainter>
#include <QtGui/QPaintEvent>
#include <QtGui/QPalette>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtWidgets/QAction>
#include <QtWidgets/QDialog>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QStyle>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace {
bool sampling=false;
bool onGuiThread() { return qApp && QThread::currentThread()==qApp->thread(); }

QString roleName(FrostedRole role) {
    switch(role) {
    case FrostedRole::Content:return QStringLiteral("content");
    case FrostedRole::Panel:return QStringLiteral("panel");
    case FrostedRole::Chrome:return QStringLiteral("chrome");
    case FrostedRole::Dialog:return QStringLiteral("dialog");
    case FrostedRole::Menu:return QStringLiteral("menu");
    case FrostedRole::ToolTip:return QStringLiteral("tooltip");
    case FrostedRole::Input:return QStringLiteral("input");
    }
    return QStringLiteral("content");
}

qreal number(const QJsonObject &object,const char *key,qreal fallback,qreal low,qreal high) {
    const qreal value=object.value(QLatin1String(key)).toDouble(fallback);
    return std::isfinite(value) ? qBound(low,value,high) : fallback;
}

QWidget *primaryWindow() {
    for(QWidget *window:QApplication::topLevelWidgets())
        if(qobject_cast<QMainWindow *>(window) && window->inherits("MainWindow")) return window;
    for(QWidget *window:QApplication::topLevelWidgets()) if(qobject_cast<QMainWindow *>(window)) return window;
    return nullptr;
}

// 跨不同DPI窗口统一使用屏幕物理坐标，避免直接相减各屏的逻辑坐标产生采样偏移。
QRectF physicalClientBounds(QWidget *window) {
    if(!window) return {};
    const HWND hwnd=reinterpret_cast<HWND>(window->internalWinId());RECT client{};POINT origin{};
    if(hwnd && GetClientRect(hwnd,&client) && ClientToScreen(hwnd,&origin))
        return QRectF(origin.x,origin.y,client.right-client.left,client.bottom-client.top);
    const qreal dpr=window->devicePixelRatioF();
    return QRectF(QPointF(window->mapToGlobal(QPoint()))*dpr,QSizeF(window->size())*dpr);
}
QPointF physicalOrigin(QWidget *widget) {
    QWidget *window=widget->window();const QPoint local=widget==window ? QPoint() : widget->mapTo(window,QPoint());
    return physicalClientBounds(window).topLeft()+QPointF(local)*window->devicePixelRatioF();
}

QWidget *lowerWindow(QWidget *window) {
    if(!window) return nullptr;
    if(auto *menu=qobject_cast<QMenu *>(window)) {
        QMenu *fallback=qobject_cast<QMenu *>(menu->parentWidget());
        if(QAction *action=menu->menuAction()) for(QWidget *candidate:action->associatedWidgets())
            if(auto *parent=qobject_cast<QMenu *>(candidate)) if(parent!=menu && parent->isVisible()) {
                if(parent->activeAction()==action) return parent;
                if(!fallback || !fallback->isVisible()) fallback=parent;
            }
        if(fallback && fallback->isVisible()) return fallback;
    }
    if(QWidget *parent=window->parentWidget()) if(parent->window()!=window) return parent->window();
    QWindow *transient=window->windowHandle() ? window->windowHandle()->transientParent() : nullptr;
    if(transient) for(QWidget *candidate:QApplication::topLevelWidgets())
        if(candidate->windowHandle()==transient && candidate!=window) return candidate;
    QWidget *main=primaryWindow();return main!=window ? main : nullptr;
}

struct Parameters {
    bool enabled=true;
    qreal density=.5;
    int refreshMs=100;
    QJsonObject roles;
    explicit Parameters(const QJsonObject &theme) {
        roles=theme.value(QStringLiteral("frostedMaterials")).toObject();
        enabled=roles.value(QStringLiteral("enabled")).toBool(true);
        density=number(roles,"sampleDensity",.5,.25,1);
        refreshMs=qRound(number(roles,"refreshIntervalMs",100,50,500));
    }
    FrostedRasterStyle style(FrostedRole role) const {
        const bool light=role==FrostedRole::Content || role==FrostedRole::Input;
        const bool medium=role==FrostedRole::Panel || role==FrostedRole::Chrome;
        FrostedRasterStyle value;
        value.tint=QColor(light || medium ? QStringLiteral("#FAFBFC") : QStringLiteral("#F7F8FA"));
        value.tintOpacity=light ? .22 : medium ? .42 : .50;
        value.blurRadius=light ? 18 : medium ? 24 : 28;
        value.saturation=light ? .72 : medium ? .66 : .62;
        value.contrast=light ? .96 : medium ? .94 : .92;
        value.grainStrength=light ? 1.8 : medium ? 2.0 : 2.2;
        const QJsonObject item=roles.value(roleName(role)).toObject();
        const QColor tint(item.value(QStringLiteral("tint")).toString());if(tint.isValid()) value.tint=tint;
        value.tintOpacity=number(item,"opacity",value.tintOpacity,0,1);
        value.blurRadius=number(item,"blurRadius",value.blurRadius,.5,48);
        value.saturation=number(item,"saturation",value.saturation,0,2);
        value.contrast=number(item,"contrast",value.contrast,.1,1.2);
        value.grainStrength=number(item,"grain",value.grainStrength,0,3);
        value.detailMix=number(item,"detailMix",value.detailMix,0,1);
        value.luminanceAdaptation=number(item,"luminanceAdaptation",value.luminanceAdaptation,0,1);
        value.vibrancy=number(item,"vibrancy",value.vibrancy,0,1);
        value.edgeHighlight=number(item,"edgeHighlight",value.edgeHighlight,0,1);
        value.cornerRadius=number(item,"cornerRadius",number(item,"radius",role==FrostedRole::Dialog ? 16 : role==FrostedRole::ToolTip ? 8 : 12,0,64),0,64);
        const qreal lightFloor=role==FrostedRole::Content ? 146 : role==FrostedRole::Input ? 164 : medium ? 198 : 204;
        value.minimumLuminance=number(item,"minimumLuminance",lightFloor,0,230);
        const QColor rim(item.value(QStringLiteral("rimColor")).toString(QStringLiteral("#DBDBDB")));
        if(rim.isValid()) value.rimColor=rim;
        value.rimWidth=number(item,"rimWidth",.5,0,8);
        value.innerShadowOpacity=number(item,"innerShadowOpacity",.025,0,1);
        return value;
    }
};

struct Surface {
    QPointer<QWidget> widget,owner;
    FrostedRole role=FrostedRole::Content;
    QRectF bounds;
    bool explicitBounds=false,inFlight=false;
    quint64 generation=0,revision=0;
    QString requestedKey,committedKey,stableKey;
    QImage material,underlying,resizePreview;
    QSize previewSize;
    qint64 previewSourceKey=0,brushSourceKey=0;
    QPointF brushOrigin;
    QPalette originalPalette;
    QBrush installedBrush;
    bool paletteInstalled=false;
    std::shared_ptr<std::atomic_bool> cancellation;
};

struct Scene {
    QImage image;
    QRectF globalBounds;
    QByteArray digest;
    QPointer<QWidget> owner;
    QRect localRect;
    qreal dpr=1;
    qint64 capturedAt=-1000;
};

class Controller final : public QObject {
public:
    explicit Controller(const QJsonObject &theme) : QObject(qApp),parameters(theme) {
        clock.start();
        worker=new QObject;worker->moveToThread(&workerThread);
        connect(&workerThread,&QThread::finished,worker,&QObject::deleteLater);
        workerThread.setObjectName(QStringLiteral("MacLightFrostedRasterWorker"));workerThread.start();
        timer.setParent(this);timer.setInterval(parameters.refreshMs);
        connect(&timer,&QTimer::timeout,this,[this] { refresh(); });
        qApp->installEventFilter(this);timer.start();
        watchBackgroundAppearance(this,[this] {
            const auto source=backgroundMaterialSource(primaryWindow());
            if(source.revision!=backgroundRevision) { backgroundRevision=source.revision;invalidate(nullptr); }
        });
    }
    ~Controller() override {
        stopping=true;timer.stop();if(qApp) qApp->removeEventFilter(this);
        for(const auto &item:surfaces) if(item->cancellation) item->cancellation->store(true);
        workerThread.quit();workerThread.wait();
        if(!QCoreApplication::closingDown()) for(const auto &item:surfaces) restore(item);
    }
    bool enabled() const { return parameters.enabled && !stopping; }
    void attach(QWidget *widget,FrostedRole role,QWidget *owner) {
        if(!widget || stopping) return;
        auto item=surfaces.value(widget);
        if(item && item->role==role && (!owner || item->owner==owner)) return;
        if(!item) {
            item=std::make_shared<Surface>();item->widget=widget;item->originalPalette=widget->palette();surfaces.insert(widget,item);
            connect(widget,&QObject::destroyed,this,[this,widget] {
                const auto removed=surfaces.take(widget);if(removed && removed->cancellation) removed->cancellation->store(true);
            });
        } else cancel(item);
        item->role=role;item->owner=owner;
        widget->setProperty("maclightFrostedMaterial",true);
        widget->setProperty("maclightFrostedRole",roleName(role));
        widget->setProperty("maclightFrostedReady",false);
        item->committedKey.clear();queue();
    }
    void detach(QWidget *widget) {
        const auto item=surfaces.take(widget);if(!item) return;
        if(item->cancellation) item->cancellation->store(true);
        if(widget) restore(item);
    }
    void bounds(QWidget *widget,const QRectF &value) {
        const auto item=surfaces.value(widget);if(!item || value.isEmpty() || item->bounds==value && item->explicitBounds) return;
        item->bounds=value;item->explicitBounds=true;cancel(item);queue();
    }
    QRectF bounds(QWidget *widget) const {
        const auto item=surfaces.value(widget);return item ? logicalBounds(item) : QRectF();
    }
    FrostedRole role(QWidget *widget) const {
        const auto item=surfaces.value(widget);return item ? item->role : FrostedRole::Content;
    }
    QImage image(QWidget *widget,bool under=false) const {
        const auto item=surfaces.value(widget);return item ? under ? item->underlying : item->material : QImage();
    }
    bool paint(QPainter &painter,QWidget *widget,const QRectF &clip) const {
        const auto item=surfaces.value(widget);if(!item || !enabled() || item->material.isNull()) return false;
        painter.save();painter.setClipRect(clip,Qt::IntersectClip);
        const QRectF target=logicalBounds(item);
        if(QSize(qRound(target.width()*widget->devicePixelRatioF()),qRound(target.height()*widget->devicePixelRatioF()))==item->material.size())
            painter.drawImage(target.topLeft(),item->material);
        else { painter.setRenderHint(QPainter::SmoothPixmapTransform);painter.drawImage(target,item->material); }
        painter.restore();return true;
    }
    void invalidate(QWidget *source) {
        if(stopping || sampling || frostedMotionSamplingActive()) return;
        if(!source) { sceneCache.clear();for(const auto &item:surfaces) cancel(item); }
        else if(auto item=surfaces.value(source)) cancel(item);
        queue();
    }
protected:
    bool eventFilter(QObject *object,QEvent *event) override {
        if(stopping || !parameters.enabled) return false;
        QWidget *widget=qobject_cast<QWidget *>(object);if(!widget) return false;
        const auto item=surfaces.value(widget);
        if(event->type()==QEvent::Paint && item && widget->property("maclightFrostedPaintSurface").toBool()) {
            auto *paint=static_cast<QPaintEvent *>(event);QPainter painter(widget);
            if(painter.isActive()) this->paint(painter,widget,paint->region().boundingRect());
        }
        if(sampling || frostedMotionSamplingActive()) return false;
        if(event->type()==QEvent::Resize || event->type()==QEvent::ScreenChangeInternal
            || event->type()==QEvent::WindowStateChange) sceneCache.remove(widget->window());
        switch(event->type()) {
        case QEvent::Show:case QEvent::ShowToParent:case QEvent::Hide:case QEvent::Move:
        case QEvent::Resize:case QEvent::ScreenChangeInternal:case QEvent::WindowStateChange:
            if(item) { if(event->type()==QEvent::Resize || event->type()==QEvent::ScreenChangeInternal) cancel(item);queue(); }
            else if(widget->isWindow()) queue();break;
        default:break;
        }
        return false;
    }
private:
    Parameters parameters;
    QHash<QWidget *,std::shared_ptr<Surface>> surfaces;
    QHash<QWidget *,Scene> sceneCache;
    QHash<QWidget *,QRectF> sceneAreas;
    QThread workerThread;QObject *worker=nullptr;QTimer timer;
    QElapsedTimer clock;
    qint64 lastRefresh=-1000;
    bool stopping=false,queued=false,refreshing=false;
    quint64 nextRevision=0,backgroundRevision=0;
    static void restore(const std::shared_ptr<Surface> &item) {
        QWidget *widget=item->widget;if(!widget) return;
        QPalette palette=widget->palette();bool changed=false;
        if(item->paletteInstalled) for(QPalette::ColorRole role:{QPalette::Window,QPalette::Base,QPalette::ToolTipBase})
            if(palette.brush(role)==item->installedBrush) { palette.setBrush(role,item->originalPalette.brush(role));changed=true; }
        widget->setProperty("maclightFrostedReady",false);widget->setProperty("maclightFrostedMaterial",false);
        if(widget->style()) { widget->style()->unpolish(widget);widget->style()->polish(widget); }
        if(changed) widget->setPalette(palette);widget->update();
    }
    static QRectF logicalBounds(const std::shared_ptr<Surface> &item) {
        return item->explicitBounds ? item->bounds : item->widget ? QRectF(item->widget->rect()) : QRectF();
    }
    void cancel(const std::shared_ptr<Surface> &item) {
        ++item->generation;if(item->cancellation) item->cancellation->store(true);
        item->inFlight=false;item->requestedKey.clear();item->committedKey.clear();item->stableKey.clear();
    }
    void synchronizeBrush(const std::shared_ptr<Surface> &item) {
        QWidget *widget=item->widget;
        if(!widget || item->material.isNull() || widget->property("maclightFrostedBrushOnly").toBool()) return;
        const QRectF bounds=logicalBounds(item);
        if(item->brushSourceKey!=item->material.cacheKey() || item->brushOrigin!=bounds.topLeft()) {
            item->installedBrush=QBrush(item->material);
            item->installedBrush.setTransform(QTransform::fromTranslate(bounds.x(),bounds.y()));
            item->brushSourceKey=item->material.cacheKey();item->brushOrigin=bounds.topLeft();
        }
        const QBrush &brush=item->installedBrush;
        QPalette palette=widget->palette();bool changed=false;
        for(QPalette::ColorRole role:{QPalette::Window,QPalette::Base,QPalette::ToolTipBase})
            if(palette.brush(role)!=brush) { palette.setBrush(role,brush);changed=true; }
        if(changed) {
            // Qt重新套用局部样式可能恢复旧底色；复用现有材质画刷，不重新模糊或改文字色。
            QScopedValueRollback<bool> guard(sampling,true);widget->setPalette(palette);
        }
        item->paletteInstalled=true;
    }
    void queue() {
        if(queued || stopping || QCoreApplication::closingDown()) return;
        const int delay=int(qMax<qint64>(1,33-(clock.elapsed()-lastRefresh)));
        queued=true;QTimer::singleShot(delay,this,[this] { queued=false;refresh(); });
    }
    std::vector<QWidget *> owners(const std::shared_ptr<Surface> &item) const {
        QWidget *window=item->widget ? item->widget->window() : nullptr;
        if(!window || window==primaryWindow()) return {};
        QWidget *owner=item->owner ? item->owner->window() : lowerWindow(window);
        if(owner==window) owner=lowerWindow(window);
        std::vector<QWidget *> chain;QSet<QWidget *> seen;
        for(QWidget *cursor=owner;cursor && cursor!=window && !seen.contains(cursor) && chain.size()<12;cursor=lowerWindow(cursor)) {
            seen.insert(cursor);chain.push_back(cursor);
        }
        std::reverse(chain.begin(),chain.end());return chain;
    }
    void collectSceneAreas() {
        sceneAreas.clear();
        for(const auto &item:surfaces) {
            QWidget *widget=item->widget;if(!widget || !widget->isVisible() || widget->window()->isMinimized()) continue;
            const qreal dpr=widget->devicePixelRatioF(),halo=qCeil(parameters.style(item->role).blurRadius*4+2);
            const QRectF bounds=logicalBounds(item).adjusted(-halo,-halo,halo,halo);
            const QRectF needed(physicalOrigin(widget)+bounds.topLeft()*dpr,bounds.size()*dpr);
            for(QWidget *owner:owners(item)) sceneAreas[owner]=sceneAreas.contains(owner) ? sceneAreas.value(owner).united(needed) : needed;
        }
        for(auto it=sceneCache.begin();it!=sceneCache.end();) {
            if(!it->owner || !sceneAreas.contains(it.key())) it=sceneCache.erase(it);else ++it;
        }
    }
    Scene scene(QWidget *window,QHash<QWidget *,Scene> &cache) {
        if(!window || !window->isVisible() || window->isMinimized()) return {};
        if(cache.contains(window)) return cache.value(window);
        const qreal dpr=window->devicePixelRatioF();const QRectF client=physicalClientBounds(window);
        QRectF needed=sceneAreas.value(window,client).intersected(client);if(needed.isEmpty()) return {};
        const auto previous=sceneCache.constFind(window);
        if(previous!=sceneCache.cend() && previous->owner==window && previous->dpr==dpr
            && clock.elapsed()-previous->capturedAt<parameters.refreshMs) {
            Scene value=*previous;value.globalBounds=QRectF(client.topLeft()+QPointF(value.localRect.topLeft())*dpr,QSizeF(value.localRect.size())*dpr);
            if(value.globalBounds.contains(needed)) { cache.insert(window,value);return value; }
        }
        // 只抓取实际浮层所需的下层区域，并留少量拖动余量；不为小菜单重画整扇主窗。
        needed=needed.adjusted(-32*dpr,-32*dpr,32*dpr,32*dpr).intersected(client);
        const QRect local=QRectF((needed.topLeft()-client.topLeft())/dpr,needed.size()/dpr).toAlignedRect().intersected(window->rect());
        const qreal density=qMin(parameters.density,768.0/qMax(1,qMax(local.width(),local.height())));
        const QSize size(qMax(1,qCeil(local.width()*density)),qMax(1,qCeil(local.height()*density)));
        if(size.width()>4096 || size.height()>4096 || qint64(size.width())*size.height()>4*1024*1024) return {};
        Scene value;value.image=QImage(size,QImage::Format_ARGB32_Premultiplied);value.image.fill(QColor(242,242,247));
        value.globalBounds=QRectF(client.topLeft()+QPointF(local.topLeft())*dpr,QSizeF(local.size())*dpr);
        value.owner=window;value.localRect=local;value.dpr=dpr;value.capturedAt=clock.elapsed();
        {
            QScopedValueRollback<bool> guard(sampling,true);QPainter painter(&value.image);painter.scale(density,density);
            window->render(&painter,QPoint(),QRegion(local),QWidget::DrawWindowBackground|QWidget::DrawChildren);
        }
        window->setProperty("maclightFrostedSceneCaptureCount",window->property("maclightFrostedSceneCaptureCount").toULongLong()+1);
        window->setProperty("maclightFrostedSceneCapturePixels",QVariant::fromValue<qulonglong>(qulonglong(size.width())*size.height()));
        value.digest=QCryptographicHash::hash(QByteArray::fromRawData(reinterpret_cast<const char *>(value.image.constBits()),int(value.image.sizeInBytes())),QCryptographicHash::Sha256);
        sceneCache.insert(window,value);cache.insert(window,value);return value;
    }
    QString stableSignature(const std::shared_ptr<Surface> &item,QHash<QWidget *,Scene> &scenes) {
        QWidget *widget=item->widget,*main=primaryWindow();if(!widget || !main) return {};
        const auto background=backgroundMaterialSource(main);const QRectF bounds=logicalBounds(item);
        const QPointF relative=physicalOrigin(widget)-physicalOrigin(main);
        QByteArray data=QByteArray::number(background.revision)+'/'+QByteArray::number(background.image.cacheKey())
            +'/'+QByteArray::number(bounds.x(),'g',12)+'/'+QByteArray::number(bounds.y(),'g',12)
            +'/'+QByteArray::number(bounds.width(),'g',12)+'/'+QByteArray::number(bounds.height(),'g',12)
            +'/'+QByteArray::number(widget->devicePixelRatioF(),'g',12)+'/'+QByteArray::number(relative.x(),'g',12)
            +'/'+QByteArray::number(relative.y(),'g',12)+'/'+QByteArray::number(main->width())+'/'+QByteArray::number(main->height());
        for(QWidget *owner:owners(item)) {
            const Scene lower=scene(owner,scenes);data+=lower.digest;
            const QPointF offset=physicalOrigin(widget)-physicalClientBounds(owner).topLeft();
            data+='/'+QByteArray::number(offset.x(),'g',12)+','+QByteArray::number(offset.y(),'g',12);
        }
        return QString::fromLatin1(QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex());
    }
    bool shareChrome(const std::shared_ptr<Surface> &item) {
        QWidget *widget=item->widget,*main=primaryWindow();
        if(!widget || widget==main || widget->window()!=main || item->role!=FrostedRole::Chrome) return false;
        const auto parent=surfaces.value(main);if(!parent || parent->material.isNull()) return true;
        const qreal dpr=widget->devicePixelRatioF();const QRectF parentBounds=logicalBounds(parent),bounds=logicalBounds(item);
        const QSize expected(qRound(parentBounds.width()*dpr),qRound(parentBounds.height()*dpr));
        QImage full=parent->material;
        if(full.size()!=expected) {
            if(parent->previewSourceKey!=full.cacheKey() || parent->previewSize!=expected) {
                parent->resizePreview=full.scaled(expected,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
                parent->resizePreview.setDevicePixelRatio(dpr);parent->previewSourceKey=full.cacheKey();parent->previewSize=expected;
            }
            full=parent->resizePreview;
        }
        const QPointF origin=QPointF(widget->mapTo(main,QPoint()))+bounds.topLeft()-parentBounds.topLeft();
        const QRect crop(qRound(origin.x()*dpr),qRound(origin.y()*dpr),qRound(bounds.width()*dpr),qRound(bounds.height()*dpr));
        if(!full.rect().contains(crop)) return true;
        const QString key=parent->committedKey+QLatin1Char('/')+QString::number(full.cacheKey())+QLatin1Char('/')
            +QString::number(crop.x())+QLatin1Char(',')+QString::number(crop.y())+QLatin1Char(',')
            +QString::number(crop.width())+QLatin1Char(',')+QString::number(crop.height());
        if(item->committedKey==key) { synchronizeBrush(item);return true; }
        item->material=full.copy(crop);item->material.setDevicePixelRatio(dpr);item->underlying=item->material;
        publish(item,key);widget->setProperty("maclightFrostedSharedChrome",true);return true;
    }
    void publish(const std::shared_ptr<Surface> &item,const QString &key) {
        QWidget *widget=item->widget;if(!widget) return;
        item->committedKey=key;item->revision=++nextRevision;
        QScopedValueRollback<bool> commitGuard(sampling,true);
        const bool firstReady=!widget->property("maclightFrostedReady").toBool();
        widget->setProperty("maclightFrostedReady",true);
        if(firstReady && widget->style()) { widget->style()->unpolish(widget);widget->style()->polish(widget); }
        synchronizeBrush(item);widget->setProperty("maclightFrostedError",QString());
        widget->setProperty("maclightFrostedDpr",item->material.devicePixelRatioF());
        widget->setProperty("maclightFrostedSourceKey",key);widget->setProperty("maclightFrostedLogicalBounds",logicalBounds(item));
        widget->setProperty("maclightFrostedRevision",QVariant::fromValue<qulonglong>(item->revision));
        if(widget==primaryWindow()) {
            // 根材质和条栏裁片在同一GUI轮提交，不留下新旧两代底板的短时接缝。
            const auto children=surfaces.values();
            for(const auto &child:children) if(child!=item && child->widget && child->widget->window()==widget
                && child->role==FrostedRole::Chrome) shareChrome(child);
        }
        widget->update();
        if(widget->isWindow()) {
            const HWND hwnd=reinterpret_cast<HWND>(widget->internalWinId());
            if(hwnd && IsWindow(hwnd) && !IsIconic(hwnd)) RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_FRAME|RDW_NOERASE|RDW_NOCHILDREN);
        }
    }
    void baseBackdrop(QPainter &painter,const QRectF &globalArea,QWidget *main,const BackgroundMaterialSource &source) {
        painter.fillRect(globalArea,QColor(242,242,247));
        if(!main || source.image.isNull() || source.imageOpacity<=0 || source.contentRect.isEmpty()) return;
        const qreal mainDpr=main->devicePixelRatioF();
        // 统一底图只供材质采样：包括标题栏的磨砂延续，但原图仍只由内容Canvas显示。
        // 整窗坐标锚定避免每块卡片独立裁图，窗口边框永远不会直接绘制原图片。
        QRectF target=physicalClientBounds(main);
        const auto mainSurface=surfaces.value(main);
        if(mainSurface && mainSurface->explicitBounds)
            target=QRectF(physicalOrigin(main)+mainSurface->bounds.topLeft()*mainDpr,mainSurface->bounds.size()*mainDpr);
        if(target.isEmpty()) return;
        const qreal factor=qMax(target.width()/source.image.width(),target.height()/source.image.height());
        const QSizeF crop(target.width()/factor,target.height()/factor);
        const QRectF cropRect((source.image.width()-crop.width())/2,(source.image.height()-crop.height())/2,crop.width(),crop.height());
        painter.save();painter.setOpacity(source.imageOpacity);painter.drawImage(target,source.image,cropRect);painter.restore();
    }
    bool build(const std::shared_ptr<Surface> &item,QHash<QWidget *,Scene> &scenes,FrostedRasterInput &input,QString &key) {
        QWidget *widget=item->widget;if(!widget || !widget->isVisible() || widget->window()->isMinimized()) return false;
        const QRectF bounds=logicalBounds(item);const qreal dpr=widget->devicePixelRatioF();
        if(bounds.isEmpty() || !std::isfinite(dpr) || dpr<=0 || bounds.width()*dpr>8192 || bounds.height()*dpr>8192) return false;
        // 与Qt窗口背缓冲采用相同的就近取整，避免175%时浮点回乘导致额外一像素。
        input.targetDpr=dpr;input.targetPixelSize=QSize(qMax(1,qRound(bounds.width()*dpr)),qMax(1,qRound(bounds.height()*dpr)));
        if(qint64(input.targetPixelSize.width())*input.targetPixelSize.height()>16*1024*1024) return false;
        input.style=parameters.style(item->role);
        // 原弹层的Surface只画一次细边；连续工具栏区域也不逐块重复包边。
        if(widget->property("maclightRoundedSurface").toBool()
            || (item->role==FrostedRole::Chrome && widget!=widget->window())) input.style.rimWidth=0;
        if(widget->objectName()==QStringLiteral("maclightBackgroundCanvas"))
            input.style.cornerRadius=qMax<qreal>(0,input.style.cornerRadius-1);
        const qreal halo=qCeil(input.style.blurRadius*4+2);
        const QRectF expanded=bounds.adjusted(-halo,-halo,halo,halo);
        // 大窗口只降低模糊输入密度；前景和最终噪点仍按真实设备像素绘制。
        const qreal density=qMin(parameters.density,768.0/qMax<qreal>(1,qMax(expanded.width(),expanded.height())));
        const QPointF globalOrigin=physicalOrigin(widget);
        const QRectF globalArea(globalOrigin+expanded.topLeft()*dpr,expanded.size()*dpr);
        const QSize sampleSize(qMax(1,qCeil(expanded.width()*density)),qMax(1,qCeil(expanded.height()*density)));
        if(sampleSize.width()>4096 || sampleSize.height()>4096 || qint64(sampleSize.width())*sampleSize.height()>4*1024*1024) return false;
        input.backdrop=QImage(sampleSize,QImage::Format_ARGB32_Premultiplied);
        if(input.backdrop.isNull()) return false;input.backdrop.fill(QColor(242,242,247));
        QWidget *main=primaryWindow();const auto background=backgroundMaterialSource(main);
        QByteArray signature=QByteArray::number(background.revision)+'/'+QByteArray::number(background.image.cacheKey())
            +'/'+QByteArray::number(background.imageOpacity,'g',12)+'/'+QByteArray::number(background.contentRect.x(),'g',12)
            +'/'+QByteArray::number(background.contentRect.y(),'g',12)+'/'+QByteArray::number(background.contentRect.width(),'g',12)
            +'/'+QByteArray::number(background.contentRect.height(),'g',12);
        QPainter painter(&input.backdrop);painter.scale(density/dpr,density/dpr);painter.translate(-globalArea.topLeft());
        baseBackdrop(painter,globalArea,main,background);
        QWidget *window=widget->window();
        const bool inMain=qobject_cast<QMainWindow *>(window)!=nullptr && window==main;
        if(!inMain) {
            for(QWidget *lower:owners(item)) {
                const Scene lowerScene=scene(lower,scenes);if(lowerScene.image.isNull()) continue;
                painter.drawImage(lowerScene.globalBounds,lowerScene.image);
                const QPointF relative=globalOrigin-lowerScene.globalBounds.topLeft();
                signature+=QByteArray::number(relative.x(),'g',12)+','+QByteArray::number(relative.y(),'g',12)
                    +','+QByteArray::number(lowerScene.globalBounds.width(),'g',12)+','+QByteArray::number(lowerScene.globalBounds.height(),'g',12);
            }
        }
        painter.end();input.backdrop.setDevicePixelRatio(density);
        // 只让实际覆盖的采样区域失效，窗口其它区域的滚动文字不触发本材质重算。
        if(!inMain) signature+=QCryptographicHash::hash(
            QByteArray::fromRawData(reinterpret_cast<const char *>(input.backdrop.constBits()),int(input.backdrop.sizeInBytes())),
            QCryptographicHash::Sha256);
        input.sampleRect=QRectF(halo,halo,bounds.width(),bounds.height());
        const QPointF relative=main ? physicalOrigin(widget)-physicalOrigin(main) : QPointF();
        input.noiseOrigin=QPoint(qRound(relative.x()+bounds.x()*dpr),qRound(relative.y()+bounds.y()*dpr));
        signature+=roleName(item->role).toUtf8()+QByteArray::number(bounds.x(),'g',12)+'/'+QByteArray::number(bounds.y(),'g',12)
            +'/'+QByteArray::number(bounds.width(),'g',12)+'/'+QByteArray::number(bounds.height(),'g',12)+'/'+QByteArray::number(dpr,'g',12);
        if(main) signature+=QByteArray::number(relative.x(),'g',12)+'/'+QByteArray::number(relative.y(),'g',12)
            +'/'+QByteArray::number(main->width())+'/'+QByteArray::number(main->height())+'/'+QByteArray::number(main->devicePixelRatioF(),'g',12);
        key=QString::fromLatin1(QCryptographicHash::hash(signature,QCryptographicHash::Sha256).toHex());return true;
    }
    void refresh() {
        if(stopping || refreshing || sampling || frostedMotionSamplingActive() || !parameters.enabled || QCoreApplication::closingDown()) return;
        if(clock.elapsed()-lastRefresh<16) { queue();return; }
        lastRefresh=clock.elapsed();
        QScopedValueRollback<bool> guard(refreshing,true);QHash<QWidget *,Scene> scenes;
        collectSceneAreas();
        const auto items=surfaces.values();
        for(const auto &item:items) {
            if(!item->widget || !item->widget->isVisible() || item->widget->window()->isMinimized() || item->inFlight) continue;
            if(shareChrome(item)) continue;
            const QString signature=stableSignature(item,scenes);
            if(item->stableKey==signature && !item->material.isNull()) { synchronizeBrush(item);continue; }
            FrostedRasterInput input;QString key;if(!build(item,scenes,input,key)) continue;
            item->stableKey=signature;
            if(item->committedKey==key && !item->material.isNull()) { synchronizeBrush(item);continue; }
            item->requestedKey=key;item->inFlight=true;
            const quint64 generation=item->generation;
            const quint64 sourceRevision=backgroundMaterialSource(primaryWindow()).revision;
            auto cancellation=std::make_shared<std::atomic_bool>(false);item->cancellation=cancellation;
            input.cancelled=[cancellation] { return cancellation->load(); };
            std::weak_ptr<Surface> weak=item;
            QMetaObject::invokeMethod(worker,[this,input,key,generation,sourceRevision,weak,cancellation] {
                if(cancellation->load()) return;
                QString error;QImage image=renderFrostedRaster(input,&error);
                QImage underneath;
                if(!image.isNull() && !cancellation->load()) {
                    const qreal sampleDpr=input.backdrop.devicePixelRatioF();
                    const QRect source(qRound(input.sampleRect.x()*sampleDpr),qRound(input.sampleRect.y()*sampleDpr),
                        qRound(input.sampleRect.width()*sampleDpr),qRound(input.sampleRect.height()*sampleDpr));
                    underneath=input.backdrop.copy(source).scaled(input.targetPixelSize,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
                    underneath.setDevicePixelRatio(input.targetDpr);
                }
                QMetaObject::invokeMethod(this,[this,weak,image,underneath,error,key,generation,sourceRevision,cancellation] {
                    const auto item=weak.lock();if(stopping || !item || !item->widget || cancellation->load() || item->generation!=generation) return;
                    item->inFlight=false;
                    QWidget *widget=item->widget;
                    if(backgroundMaterialSource(primaryWindow()).revision!=sourceRevision) { queue();return; }
                    if(image.isNull()) { item->stableKey.clear();widget->setProperty("maclightFrostedError",error);return; }
                    item->material=image;item->underlying=underneath;publish(item,key);
                    // 下层完成后由统一采样节拍更新上层，避免每份结果再次触发整窗口采样。
                },Qt::QueuedConnection);
            },Qt::QueuedConnection);
        }
    }
};
QPointer<Controller> controller;
}

bool installFrostedMaterial(const QJsonObject &theme) {
    if(!onGuiThread() || QCoreApplication::closingDown()) return false;
    if(controller) delete controller;controller=new Controller(theme);return controller->enabled();
}
void removeFrostedMaterial() { if(onGuiThread() && controller) delete controller; }
bool frostedMaterialEnabled() { return onGuiThread() && controller && controller->enabled(); }
void attachFrostedSurface(QWidget *widget,FrostedRole role,QWidget *owner) { if(onGuiThread() && controller) controller->attach(widget,role,owner); }
void detachFrostedSurface(QWidget *widget) { if(onGuiThread() && controller) controller->detach(widget); }
void setFrostedSurfaceBounds(QWidget *widget,const QRectF &bounds) { if(onGuiThread() && controller) controller->bounds(widget,bounds); }
void invalidateFrostedSource(QWidget *source) { if(onGuiThread() && controller) controller->invalidate(source); }
bool paintFrostedMaterial(QPainter &painter,QWidget *widget,const QRectF &clip) { return onGuiThread() && controller && controller->paint(painter,widget,clip); }
QImage frostedMaterialImage(QWidget *widget) { return onGuiThread() && controller ? controller->image(widget) : QImage(); }
QImage frostedUnderlyingImage(QWidget *widget) { return onGuiThread() && controller ? controller->image(widget,true) : QImage(); }
QRectF frostedMaterialBounds(QWidget *widget) { return onGuiThread() && controller ? controller->bounds(widget) : QRectF(); }
FrostedRole frostedMaterialRole(QWidget *widget) { return onGuiThread() && controller ? controller->role(widget) : FrostedRole::Content; }
bool frostedSamplingActive() { return sampling; }
