#include "FrostedMotion.h"
#include "FrostedMaterial.h"
#include "FrostedControlMotion.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEasingCurve>
#include <QtCore/QEvent>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QtMath>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QRegion>
#include <QtWidgets/QApplication>
#include <QtWidgets/QGraphicsEffect>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QWidget>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace {
constexpr const char *Owned="maclightFrostedMotionOwned";
int samplingDepth=0;
bool guiThread() { return qApp && QThread::currentThread()==qApp->thread(); }
QEasingCurve motionCurve=[] {
    QEasingCurve curve(QEasingCurve::BezierSpline);
    curve.addCubicBezierSegment(QPointF(.25,.46),QPointF(.45,.94),QPointF(1,1));return curve;
}();
void configureCurve(const QJsonObject &theme) {
    const QJsonArray values=theme.value(QStringLiteral("frostedMaterials")).toObject()
        .value(QStringLiteral("motion")).toObject().value(QStringLiteral("easing")).toArray();
    qreal points[4]={.25,.46,.45,.94};bool valid=values.size()==4;
    for(int index=0;valid && index<4;++index) {
        const qreal value=values[index].toDouble(-1);
        if(!std::isfinite(value) || value<0 || value>1) valid=false;else points[index]=value;
    }
    if(!valid) { points[0]=.25;points[1]=.46;points[2]=.45;points[3]=.94; }
    // 控制点限制在单位范围内，保持无回弹；原动作与隐藏时刻不参与缓动。
    QEasingCurve curve(QEasingCurve::BezierSpline);
    curve.addCubicBezierSegment(QPointF(points[0],points[1]),QPointF(points[2],points[3]),QPointF(1,1));motionCurve=curve;
}
qreal eased(qreal value) { return motionCurve.valueForProgress(qBound<qreal>(0,value,1)); }
struct Settings {
    bool enabled=true,closeTail=true;int openMs=250,closeMs=150;qreal startScale=1;
    explicit Settings(const QJsonObject &theme) {
        const QJsonObject motion=theme.value(QStringLiteral("frostedMaterials")).toObject().value(QStringLiteral("motion")).toObject();
        enabled=motion.value(QStringLiteral("enabled")).toBool(true);
        closeTail=motion.value(QStringLiteral("closeTail")).toBool(true);
        openMs=qBound(1,motion.value(QStringLiteral("openDurationMs")).toInt(250),600);
        closeMs=qBound(1,motion.value(QStringLiteral("closeDurationMs")).toInt(150),400);
        const qreal scale=motion.value(QStringLiteral("startScale")).toDouble(1);
        startScale=std::isfinite(scale) ? qBound<qreal>(.95,scale,1) : 1;
    }
};

class MotionEffect final : public QGraphicsEffect {
public:
    MotionEffect(QWidget *owner) : QGraphicsEffect(owner),surface(owner) {
        setObjectName(QStringLiteral("maclightFrostedMotionEffect"));setProperty(Owned,true);setEnabled(false);
    }
    void animate(qreal value,qreal initialScale) { if(value==0) { sourceImage=QImage();sourceKey=0; }blending=false;progress=value;scale=initialScale+(1-initialScale)*value;setEnabled(value<1);update(); }
    void blend(const QImage &oldFrame,const QImage &newFrame,qreal value) { blending=true;before=oldFrame;after=newFrame;progress=value;setEnabled(value<1);update(); }
    QImage frame() const { return blending ? frostedCrossfadeFrame(before,after,progress) : sourceImage; }
    void discardFrame() { sourceImage=QImage();sourceKey=0;before=QImage();after=QImage(); }
protected:
    void draw(QPainter *painter) override {
        if(blending) { if(progress>=1) drawSource(painter);else painter->drawImage(QPointF(),frame());return; }
        if(!surface || progress>=1) { drawSource(painter);return; }
        QPoint offset;
        QPixmap source;
        {
            // 效果层获取自身前景不是新的界面内容，不能再次触发材质或控件采样。
            QScopedValueRollback<int> guard(samplingDepth,samplingDepth+1);
            source=sourcePixmap(Qt::LogicalCoordinates,&offset,NoPad);
        }
        if(source.isNull()) { drawSource(painter);return; }
        const qreal dpr=surface->devicePixelRatioF();
        const QSize pixels=source.size();
        if(pixels.isEmpty()) return;
        if(sourceKey!=source.cacheKey() || sourceImage.size()!=pixels || sourceOffset!=offset || !qFuzzyCompare(sourceImage.devicePixelRatioF(),dpr)) {
            sourceImage=QImage(pixels,QImage::Format_ARGB32_Premultiplied);sourceImage.setDevicePixelRatio(dpr);sourceImage.fill(Qt::transparent);
            { QPainter capture(&sourceImage);capture.drawPixmap(offset,source); }
            sourceKey=source.cacheKey();sourceOffset=offset;
            surface->setProperty("maclightFrostedMotionSourceCopyCount",QVariant::fromValue<qulonglong>(++sourceCopies));
        }
        painter->save();painter->setClipRect(surface->rect(),Qt::IntersectClip);
        // 底板始终完整不透明，缩放边缘不依赖顶层透明背板或桌面像素。
        // 3.7.13：对话框的窗口底色是透明的（由磨砂材质绘制），以前这里退回固定的近白色 (247,248,250)，
        // 深色主题下打开设置等窗口时会先白一下再淡入。改用当前主题的应用窗口底色。
        const QBrush base=surface->palette().brush(QPalette::Window);
        if(!base.isOpaque()) { QColor themed=qApp->palette().color(QPalette::Window);themed.setAlpha(255);painter->fillRect(surface->rect(),themed); }
        painter->fillRect(surface->rect(),base);
        const QImage under=frostedUnderlyingImage(surface);
        if(!under.isNull()) painter->drawImage(frostedMaterialBounds(surface),under);
        painter->setOpacity(painter->opacity()*progress);
        const QPointF center=QRectF(surface->rect()).center();
        painter->translate(center);painter->scale(scale,scale);painter->translate(-center);
        painter->drawImage(QPointF(),sourceImage);painter->restore();
        surface->setProperty("maclightFrostedMotionForegroundDpr",dpr);
        surface->setProperty("maclightFrostedMotionForegroundPixels",sourceImage.size());
    }
private:
    QPointer<QWidget> surface;QImage sourceImage,before,after;QPoint sourceOffset;quint64 sourceKey=0;qulonglong sourceCopies=0;qreal progress=1,scale=1;bool blending=false;
};

LRESULT CALLBACK tailProcedure(HWND window,UINT message,WPARAM wparam,LPARAM lparam) {
    if(message==WM_NCHITTEST) return HTTRANSPARENT;
    if(message==WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if(message==WM_ERASEBKGND) return 1;
    if(message==WM_PAINT) { PAINTSTRUCT paint;BeginPaint(window,&paint);EndPaint(window,&paint);return 0; }
    return DefWindowProcW(window,message,wparam,lparam);
}

QImage clippedNativeShape(const QImage &image,HWND owner,const QRect &imageBounds) {
    HRGN native=CreateRectRgn(0,0,0,0);if(!native) return QImage();
    SetLastError(0);const int type=GetWindowRgn(owner,native);const DWORD regionError=GetLastError();RECT frame{};
    if(type==ERROR) { DeleteObject(native);return regionError ? QImage() : image; }
    if(type==NULLREGION) { DeleteObject(native);return QImage(); }
    const DWORD bytes=GetRegionData(native,0,nullptr);
    if(!GetWindowRect(owner,&frame) || !bytes || bytes>4*1024*1024) { DeleteObject(native);return QImage(); }
    std::vector<unsigned char> storage(bytes);auto *data=reinterpret_cast<RGNDATA *>(storage.data());
    const DWORD read=GetRegionData(native,bytes,data);DeleteObject(native);
    if(!read || read>bytes || data->rdh.dwSize!=sizeof(RGNDATAHEADER) || data->rdh.iType!=RDH_RECTANGLES
        || data->rdh.nCount>(bytes-sizeof(RGNDATAHEADER))/sizeof(RECT)) return QImage();
    QRegion region;const RECT *rectangles=reinterpret_cast<const RECT *>(data->Buffer);
    for(DWORD index=0;index<data->rdh.nCount;++index) {
        const RECT &part=rectangles[index];
        if(part.right>part.left && part.bottom>part.top) region|=QRect(part.left,part.top,part.right-part.left,part.bottom-part.top);
    }
    region.translate(frame.left-imageBounds.x(),frame.top-imageBounds.y());
    QImage clipped(image.size(),QImage::Format_ARGB32_Premultiplied);clipped.fill(Qt::transparent);
    QPainter painter(&clipped);painter.setClipRegion(region);painter.drawImage(QPoint(),image);return clipped;
}

class VisualTail final {
public:
    VisualTail(const QString &className,QWidget *target,const QImage &image,const QRect &rectangle,int duration,qreal initialProgress,qreal initialScale,bool complete)
        : owner(target),key(reinterpret_cast<quintptr>(target)),source(image.convertToFormat(QImage::Format_ARGB32_Premultiplied)),bounds(rectangle),milliseconds(duration),startProgress(initialProgress),startScale(initialScale),fullFrame(complete) {
        source.setDevicePixelRatio(1);
        const HWND original=reinterpret_cast<HWND>(target->internalWinId());
        if(!original || !IsWindow(original) || source.isNull() || source.size()!=bounds.size() || bounds.width()>16384 || bounds.height()>16384
            || qint64(bounds.width())*bounds.height()>32*1024*1024) { error=ERROR_INVALID_PARAMETER;return; }
        source=clippedNativeShape(source,original,bounds);
        if(source.isNull()) { error=ERROR_INVALID_DATA;return; }
        if(createSurface(className,(GetWindowLongPtrW(original,GWL_EXSTYLE)&WS_EX_TOPMOST)!=0)) reveal(original);
    }
    VisualTail(const QString &className,quintptr targetKey,const QImage &image,const QRect &rectangle,bool topmost,HWND insertAfter,bool keepWhenInactive)
        : key(targetKey),source(image),bounds(rectangle),milliseconds(150),startProgress(1),startScale(1),fullFrame(true),
          systemVisual(true),keepInactive(keepWhenInactive) {
        // 系统动作尾段只持有预先裁好的像素与标量，不再访问可能已经销毁的原控件。
        if(source.isNull() || source.format()!=QImage::Format_ARGB32_Premultiplied || source.size()!=bounds.size()) { error=ERROR_INVALID_PARAMETER;return; }
        source.setDevicePixelRatio(1);
        if(createSurface(className,topmost)) reveal(insertAfter);
    }
    ~VisualTail() {
        if(window && IsWindow(window)) DestroyWindow(window);
        if(memory && previous) SelectObject(memory,previous);
        if(bitmap) DeleteObject(bitmap);if(memory) DeleteDC(memory);
        if(owner) {
            owner->setProperty("maclightFrostedTailVisible",false);owner->setProperty("maclightFrostedTailHandle",QVariant());
            owner->setProperty("maclightFrostedTailError",quint32(error));
            owner->setProperty("maclightFrostedTailState",error ? QStringLiteral("failed") : QStringLiteral("finished"));
        }
        if(systemVisual && qApp && qApp->property("maclightFrostedWindowTransitionHandle").toULongLong()==reinterpret_cast<quintptr>(window)) {
            qApp->setProperty("maclightFrostedWindowTransitionHandle",QVariant::fromValue<qulonglong>(0));
            qApp->setProperty("maclightFrostedWindowTransitionState",error ? QStringLiteral("failed") : QStringLiteral("finished"));
        }
    }
    bool update() {
        if(!window || !memory || !previous || !bits) return false;
        const qreal remaining=1-eased(qreal(clock.elapsed())/milliseconds);
        if(remaining<=0) return false;
        BYTE alpha=255;
        if(qFuzzyCompare(startScale,1.0)) {
            // 不缩放时复用预乘源 DIB，仅变更整层淡出系数，不逐帧重分配整窗图像。
            if(!copiedSource) {
                for(int y=0;y<source.height();++y) std::memcpy(static_cast<unsigned char *>(bits)+size_t(y)*source.width()*4,source.constScanLine(y),size_t(source.width())*4);
                copiedSource=true;++sourceCopies;
            }
            alpha=BYTE(qBound(0,qRound(remaining*startProgress*255),255));
        } else {
            QImage frame(source.size(),QImage::Format_ARGB32_Premultiplied);frame.fill(Qt::transparent);
            {
                QPainter painter(&frame);painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.setOpacity(remaining*startProgress);
                const qreal scale=startScale+(1-startScale)*remaining;
                const QPointF center=QRectF(frame.rect()).center();painter.translate(center);painter.scale(scale,scale);painter.translate(-center);
                painter.drawImage(QPoint(),source);
            }
            for(int y=0;y<frame.height();++y) std::memcpy(static_cast<unsigned char *>(bits)+size_t(y)*frame.width()*4,frame.constScanLine(y),size_t(frame.width())*4);
            ++sourceCopies;
        }
        if(owner) owner->setProperty("maclightFrostedTailSourceCopyCount",QVariant::fromValue<qulonglong>(sourceCopies));
        POINT destination{bounds.x(),bounds.y()},origin{};SIZE size{bounds.width(),bounds.height()};BLENDFUNCTION blend{AC_SRC_OVER,0,alpha,AC_SRC_ALPHA};
        SetLastError(0);const BOOL result=UpdateLayeredWindow(window,nullptr,&destination,&size,memory,&origin,0,&blend,ULW_ALPHA);
        if(!result) { error=GetLastError();if(!error) error=ERROR_GEN_FAILURE;return false; }
        ++uploads;
        if(systemVisual && qApp) {
            qApp->setProperty("maclightFrostedWindowTransitionUploadCount",QVariant::fromValue<qulonglong>(uploads));
            qApp->setProperty("maclightFrostedWindowTransitionSourceCopyCount",QVariant::fromValue<qulonglong>(sourceCopies));
            qApp->setProperty("maclightFrostedWindowTransitionAlpha",int(alpha));
        }
        return true;
    }
    QPointer<QWidget> owner;quintptr key=0;HWND window=nullptr;DWORD error=0;bool valid=false,fullFrame=false,systemVisual=false,keepInactive=false;qulonglong uploads=0;
private:
    QImage source;QRect bounds;int milliseconds;qreal startProgress,startScale;QElapsedTimer clock;bool copiedSource=false;qulonglong sourceCopies=0;
    HDC memory=nullptr;HBITMAP bitmap=nullptr;HGDIOBJ previous=nullptr;void *bits=nullptr;
    bool createSurface(const QString &className,bool topmost) {
        window=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,
            reinterpret_cast<LPCWSTR>(className.utf16()),L"",WS_POPUP,0,0,0,0,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!window) { error=GetLastError();if(!error) error=ERROR_GEN_FAILURE;return false; }
        memory=CreateCompatibleDC(nullptr);
        BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=source.width();info.bmiHeader.biHeight=-source.height();
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
        bitmap=memory ? CreateDIBSection(memory,&info,DIB_RGB_COLORS,&bits,nullptr,0) : nullptr;
        if(!bitmap || !bits) { error=GetLastError();if(!error) error=ERROR_NOT_ENOUGH_MEMORY;return false; }
        previous=SelectObject(memory,bitmap);
        if(!previous || previous==HGDI_ERROR) { previous=nullptr;error=ERROR_GEN_FAILURE;return false; }
        if(topmost && !SetWindowPos(window,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE)) {
            error=GetLastError();if(!error) error=ERROR_GEN_FAILURE;return false;
        }
        return true;
    }
    void reveal(HWND insertAfter) {
        clock.start();if(!update()) return;
        if(!SetWindowPos(window,insertAfter,bounds.x(),bounds.y(),bounds.width(),bounds.height(),SWP_NOACTIVATE|SWP_NOOWNERZORDER|SWP_SHOWWINDOW)) {
            error=GetLastError();if(!error) error=ERROR_GEN_FAILURE;ShowWindow(window,SW_HIDE);return;
        }
        valid=true;
    }
};

struct SystemFrame {
    QPointer<QWidget> widget;quintptr identity=0;HWND native=nullptr,previous=nullptr;
    QImage image;QRect bounds,before;quint32 command=0;qreal dpr=1;
    quint32 nativeDpi=0;bool visible=false,iconic=false,zoomed=false,topmost=false,fromMinimized=false,awaitingResult=false;
};

quint32 nativeWindowDpi(HWND window) {
    using ReadDpi=UINT(WINAPI *)(HWND);
    static const auto read=reinterpret_cast<ReadDpi>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"GetDpiForWindow"));
    return read ? read(window) : 0;
}
QRect nativeWindowBounds(HWND window) {
    RECT bounds{};return GetWindowRect(window,&bounds) ? QRect(bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top) : QRect();
}

struct MotionState {
    QPointer<QWidget> widget;QPointer<MotionEffect> effect;QImage cachedClient,cachedFull;QRect clientBounds,fullBounds;
    qreal radius=8,progress=1,hoverProgress=1;QElapsedTimer clock,hoverClock,snapshotClock;qulonglong captures=0;
    bool animating=false,snapshotQueued=false,hovering=false,hoverQueued=false;QImage hoverBefore,pendingHoverBefore;QMetaObject::Connection hovered;
};

class Controller final : public QObject {
public:
    explicit Controller(const QJsonObject &theme) : QObject(qApp),settings(theme) {
        setObjectName(QStringLiteral("maclightFrostedMotion"));
        className=QStringLiteral("MacLightFrostedTail_%1_%2").arg(GetCurrentProcessId()).arg(reinterpret_cast<quintptr>(&tailProcedure),0,16);
        WNDCLASSW type{};type.lpfnWndProc=tailProcedure;type.hInstance=GetModuleHandleW(nullptr);type.lpszClassName=reinterpret_cast<LPCWSTR>(className.utf16());
        const ATOM atom=RegisterClassW(&type);registered=atom || GetLastError()==ERROR_CLASS_ALREADY_EXISTS;
        timer=new QTimer(this);timer->setInterval(16);connect(timer,&QTimer::timeout,this,[this] { tick(); });
        qApp->installEventFilter(this);connect(qApp,&QCoreApplication::aboutToQuit,this,[this] { shutdown(); });
    }
    ~Controller() override { shutdown();if(registered) UnregisterClassW(reinterpret_cast<LPCWSTR>(className.utf16()),GetModuleHandleW(nullptr)); }
    void configure(const QJsonObject &theme) { settings=Settings(theme); }
    bool attach(QWidget *widget,qreal radius) {
        if(stopping || !widget || !widget->isWindow()) return false;
        auto found=states.find(widget);if(found!=states.end()) { found.value()->radius=radius;return true; }
        if(widget->graphicsEffect() && !widget->graphicsEffect()->property(Owned).toBool()) {
            widget->setProperty("maclightFrostedMotionState",QStringLiteral("original-effect-preserved"));return false;
        }
        auto state=std::make_shared<MotionState>();state->widget=widget;state->radius=radius;
        state->effect=new MotionEffect(widget);widget->setGraphicsEffect(state->effect);states.insert(widget,state);
        connect(widget,&QObject::destroyed,this,[this,widget] { states.remove(widget); });
        if(auto *menu=qobject_cast<QMenu *>(widget)) state->hovered=connect(menu,&QMenu::hovered,this,[this,state] { menuHover(state); });
        widget->setProperty("maclightFrostedMotionState",QStringLiteral("settled"));widget->setProperty("maclightFrostedMotionProgress",1.0);
        if(widget->isVisible()) begin(state);return true;
    }
    void detach(QWidget *widget) {
        const auto state=states.take(widget);if(!state) return;
        disconnect(state->hovered);
        cancelTails(reinterpret_cast<quintptr>(widget));
        if(widget && state->effect && widget->graphicsEffect()==state->effect) widget->setGraphicsEffect(nullptr);
        if(widget) { widget->setProperty("maclightFrostedMotionState",QVariant());widget->setProperty("maclightFrostedMotionProgress",QVariant()); }
    }
    qreal progress(QWidget *widget) const { const auto state=states.value(widget);return state ? state->progress : 1; }
    void setProvider(const FrostedMotionFrameProvider &value) { provider=value;for(const auto &state:states) queueSnapshot(state); }
    quint64 prepareSystem(QWidget *window,quint32 command) {
        command&=0xfff0;
        if(stopping || !settings.enabled || !settings.closeTail || !registered || !provider || !window
            || !qobject_cast<QMainWindow *>(window) || window->window()!=window || pendingWindows.contains(window) || systemPending.size()>=4
            || (command!=SC_MINIMIZE && command!=SC_MAXIMIZE && command!=SC_RESTORE && command!=SC_CLOSE)) return 0;
        QElapsedTimer elapsed;elapsed.start();
        const auto finish=[&elapsed](quint64 token) {
            if(qApp) { qApp->setProperty("maclightFrostedWindowPrepareMs",elapsed.elapsed());
                qApp->setProperty("maclightFrostedWindowTransitionState",token ? QStringLiteral("prepared") : QStringLiteral("no-frame")); }
            return token;
        };
        auto frame=std::make_shared<SystemFrame>();frame->widget=window;frame->identity=reinterpret_cast<quintptr>(window);
        frame->native=reinterpret_cast<HWND>(window->internalWinId());frame->command=command;frame->dpr=window->devicePixelRatioF();
        if(!frame->native || !IsWindow(frame->native)) return finish(0);
        frame->before=nativeWindowBounds(frame->native);frame->visible=IsWindowVisible(frame->native);
        frame->iconic=IsIconic(frame->native);frame->zoomed=IsZoomed(frame->native);
        frame->topmost=(GetWindowLongPtrW(frame->native,GWL_EXSTYLE)&WS_EX_TOPMOST)!=0;
        frame->previous=GetWindow(frame->native,GW_HWNDPREV);frame->nativeDpi=nativeWindowDpi(frame->native);
        if((command==SC_MAXIMIZE && frame->zoomed) || (command==SC_MINIMIZE && frame->iconic)
            || (command==SC_RESTORE && frame->visible && !frame->iconic && !frame->zoomed)) return finish(0);
        if(command==SC_RESTORE && (frame->iconic || !frame->visible)) {
            if(!minimizedFrame || minimizedFrame->widget!=window || minimizedFrame->native!=frame->native
                || !qFuzzyCompare(minimizedFrame->dpr,frame->dpr) || minimizedFrame->nativeDpi!=frame->nativeDpi) return finish(0);
            frame->image=minimizedFrame->image;frame->bounds=minimizedFrame->bounds;frame->fromMinimized=true;
        } else {
            if(!frame->visible || frame->iconic || frame->before.isEmpty()) return finish(0);
            QImage image;
            {
                QScopedValueRollback<int> guard(samplingDepth,samplingDepth+1);
                image=provider(window,&frame->bounds);
            }
            if(image.isNull() || image.size()!=frame->bounds.size() || frame->bounds!=frame->before
                || image.width()>8192 || image.height()>8192 || qint64(image.width())*image.height()>16*1024*1024) return finish(0);
            frame->image=clippedNativeShape(image.convertToFormat(QImage::Format_ARGB32_Premultiplied),frame->native,frame->bounds);
            if(frame->image.isNull()) return finish(0);
            image=QImage();
            frame->image.setDevicePixelRatio(1);++systemCaptures;
        }
        if(!trackedSystemWindows.contains(window)) {
            trackedSystemWindows.insert(window);
            connect(window,&QObject::destroyed,this,[this,window] {
                trackedSystemWindows.remove(window);pendingWindows.remove(window);
                if(minimizedFrame && minimizedFrame->identity==reinterpret_cast<quintptr>(window)) minimizedFrame.reset();
            });
        }
        cancelTails(frame->identity);
        if(++nextSystemToken==0) ++nextSystemToken;
        systemPending.insert(nextSystemToken,frame);pendingWindows.insert(window,nextSystemToken);
        if(qApp) qApp->setProperty("maclightFrostedWindowCaptureCount",QVariant::fromValue<qulonglong>(systemCaptures));
        return finish(nextSystemToken);
    }
    void completeSystem(quint64 token) {
        const auto pending=systemPending.value(token);
        if(pending && pending->command==SC_CLOSE && !pending->widget.isNull() && IsWindow(pending->native)
            && IsWindowVisible(pending->native) && !IsIconic(pending->native)) {
            // Qt 可在原窗口过程返回后才投递关闭事件；只延后视觉结果检查，不延后或补发原动作。
            pending->awaitingResult=true;queueSystemCheck();
            if(qApp) qApp->setProperty("maclightFrostedWindowTransitionState",QStringLiteral("awaiting-result"));return;
        }
        finishSystem(token);
    }
    void finishSystem(quint64 token) {
        const auto frame=systemPending.take(token);if(!frame || stopping) return;
        QWidget *identity=reinterpret_cast<QWidget *>(frame->identity);
        if(pendingWindows.value(identity)==token) pendingWindows.remove(identity);
        const bool alive=!frame->widget.isNull() && IsWindow(frame->native);
        const bool visible=alive && IsWindowVisible(frame->native),iconic=alive && IsIconic(frame->native),zoomed=alive && IsZoomed(frame->native);
        bool changed=false;
        switch(frame->command) {
        case SC_CLOSE:changed=!alive || !visible || iconic;break;
        case SC_MINIMIZE:changed=iconic || (frame->visible && !visible);break;
        case SC_MAXIMIZE:changed=visible && zoomed && !frame->zoomed;break;
        case SC_RESTORE:changed=visible && !iconic && (frame->iconic || !frame->visible || (frame->zoomed && !zoomed));break;
        default:break;
        }
        if(!changed) { if(qApp) qApp->setProperty("maclightFrostedWindowTransitionState",QStringLiteral("unchanged"));return; }
        if(frame->fromMinimized) {
            const QRect current=nativeWindowBounds(frame->native);
            if(current.size()!=frame->bounds.size() || nativeWindowDpi(frame->native)!=frame->nativeDpi) {
                if(qApp) qApp->setProperty("maclightFrostedWindowTransitionState",QStringLiteral("native-only"));return;
            }
            frame->bounds.moveTopLeft(current.topLeft());minimizedFrame.reset();
        } else if(frame->command==SC_MINIMIZE && alive && (iconic || !visible)) {
            // 只保留最近一次主窗最小化快照；关闭销毁即释放，不持续采样或累积多窗大图。
            minimizedFrame=std::make_shared<SystemFrame>(*frame);
        }
        if(frame->command!=SC_CLOSE) if(const auto state=states.value(identity)) if(state->widget) {
            state->animating=false;state->hovering=false;state->progress=1;
            if(state->effect) state->effect->animate(1,1);
            state->widget->setProperty("maclightFrostedMotionState",QStringLiteral("settled"));
            state->widget->setProperty("maclightFrostedMotionProgress",1.0);
        }
        cancelTails(frame->identity);
        HWND preceding=visible ? GetWindow(frame->native,GW_HWNDPREV) : frame->previous;
        if(!preceding || !IsWindow(preceding) || bool(GetWindowLongPtrW(preceding,GWL_EXSTYLE)&WS_EX_TOPMOST)!=frame->topmost)
            preceding=frame->topmost ? HWND_TOPMOST : HWND_TOP;
        auto tail=std::make_unique<VisualTail>(className,frame->identity,frame->image,frame->bounds,frame->topmost,preceding,
            frame->command==SC_MINIMIZE || frame->command==SC_CLOSE);
        if(qApp) {
            qApp->setProperty("maclightFrostedWindowTransitionError",quint32(tail->error));
            qApp->setProperty("maclightFrostedWindowTransitionState",tail->valid ? QStringLiteral("playing") : QStringLiteral("failed"));
        }
        if(tail->valid) {
            if(qApp) {
                qApp->setProperty("maclightFrostedWindowTransitionHandle",QVariant::fromValue<qulonglong>(reinterpret_cast<quintptr>(tail->window)));
                qApp->setProperty("maclightFrostedWindowTransitionCount",QVariant::fromValue<qulonglong>(++systemTransitions));
                qApp->setProperty("maclightFrostedWindowTransitionDurationMs",150);qApp->setProperty("maclightFrostedWindowTransitionScale",1.0);
            }
            tails.push_back(std::move(tail));timer->start();
        }
    }
    void shutdown() {
        if(stopping) return;stopping=true;if(timer) timer->stop();qApp->removeEventFilter(this);tails.clear();
        systemPending.clear();pendingWindows.clear();minimizedFrame.reset();
        const auto keys=states.keys();for(QWidget *widget:keys) detach(widget);states.clear();provider={};
    }
protected:
    bool eventFilter(QObject *object,QEvent *event) override {
        if(stopping || samplingDepth || frostedControlMotionSamplingActive() || frostedSamplingActive()) return false;
        if(event->type()==QEvent::ApplicationDeactivate) {
            tails.erase(std::remove_if(tails.begin(),tails.end(),[](const std::unique_ptr<VisualTail> &tail) { return !tail->keepInactive; }),tails.end());return false;
        }
        if(!systemPending.isEmpty() && (event->type()==QEvent::Show || event->type()==QEvent::Hide
            || event->type()==QEvent::Close || event->type()==QEvent::Destroy || event->type()==QEvent::WindowActivate
            || event->type()==QEvent::WindowDeactivate))
            for(const auto &pending:systemPending) if(pending->awaitingResult) { queueSystemCheck();break; }
        auto *widget=qobject_cast<QWidget *>(object);if(!widget) return false;
        const auto state=states.value(widget->window());if(!state || !state->widget) return false;
        if(widget==state->widget) {
            if(event->type()==QEvent::Show) begin(state);
            else if(event->type()==QEvent::Hide) close(state);
            else if(event->type()==QEvent::Move) {
                // 位移不改变本地前景；只平移已有尾段坐标，不重新绘制整个窗口。
                const HWND handle=reinterpret_cast<HWND>(widget->internalWinId());POINT origin{};
                if(handle && !IsIconic(handle) && !widget->isMinimized() && ClientToScreen(handle,&origin) && !state->clientBounds.isEmpty()) {
                    const QPoint change=QPoint(origin.x,origin.y)-state->clientBounds.topLeft();
                    state->clientBounds.translate(change);state->fullBounds.translate(change);
                }
            }
            else if(event->type()==QEvent::Resize || event->type()==QEvent::ScreenChangeInternal) {
                if(state->hovering && event->type()!=QEvent::Move) {
                    state->hovering=false;if(state->effect) state->effect->animate(1,1);
                    widget->setProperty("maclightFrostedMenuHoverProgress",1.0);
                }
                state->cachedClient=QImage();state->cachedFull=QImage();
                if(state->effect) state->effect->discardFrame();
                queueSnapshot(state);
            }
            else if(event->type()==QEvent::Leave && qobject_cast<QMenu *>(widget)) menuHover(state);
        }
        if(event->type()==QEvent::Paint) queueSnapshot(state);
        return false;
    }
private:
    Settings settings;QString className;bool registered=false,stopping=false;QTimer *timer=nullptr;
    QHash<QWidget *,std::shared_ptr<MotionState>> states;std::vector<std::unique_ptr<VisualTail>> tails;FrostedMotionFrameProvider provider;
    QHash<quint64,std::shared_ptr<SystemFrame>> systemPending;QHash<QWidget *,quint64> pendingWindows;QSet<QWidget *> trackedSystemWindows;
    std::shared_ptr<SystemFrame> minimizedFrame;quint64 nextSystemToken=0,systemCaptures=0,systemTransitions=0;bool systemCheckQueued=false;
    void queueSystemCheck() {
        if(stopping || systemCheckQueued) return;systemCheckQueued=true;
        QTimer::singleShot(16,this,[this] {
            systemCheckQueued=false;if(stopping) return;
            const auto keys=systemPending.keys();
            for(quint64 token:keys) {
                const auto pending=systemPending.value(token);if(!pending || !pending->awaitingResult) continue;
                const bool ended=pending->widget.isNull() || !IsWindow(pending->native) || !IsWindowVisible(pending->native) || IsIconic(pending->native);
                // 原确认窗口仍在时等待其正常隐显事件，不循环抓图或替用户决定关闭结果。
                if(ended || !QApplication::activeModalWidget()) finishSystem(token);
            }
        });
    }
    void cancelTails(quintptr key) { tails.erase(std::remove_if(tails.begin(),tails.end(),[key](const std::unique_ptr<VisualTail> &tail) { return tail->key==key; }),tails.end()); }
    void begin(const std::shared_ptr<MotionState> &state) {
        QWidget *widget=state->widget;if(!widget || state->animating) return;cancelTails(reinterpret_cast<quintptr>(widget));
        if(!settings.enabled || !state->effect || widget->graphicsEffect()!=state->effect) { state->progress=1;return; }
        state->cachedClient=QImage();state->cachedFull=QImage();state->progress=0;state->hovering=false;state->animating=true;state->clock.start();state->effect->animate(0,settings.startScale);
        widget->setProperty("maclightFrostedMotionState",QStringLiteral("opening"));widget->setProperty("maclightFrostedMotionProgress",0.0);timer->start();
    }
    void queueSnapshot(const std::shared_ptr<MotionState> &state) {
        if(stopping || state->snapshotQueued || state->animating || state->hovering || state->hoverQueued || !state->widget) return;
        state->snapshotQueued=true;
        const int delay=state->snapshotClock.isValid() ? qMax(0,100-int(qMin<qint64>(100,state->snapshotClock.elapsed()))) : 0;
        // 合并连续重绘，最多每百毫秒更新关闭缓存；实时材质与原窗口绘制不受此限频影响。
        QTimer::singleShot(delay,this,[this,state] { state->snapshotQueued=false;snapshot(state); });
    }
    void snapshot(const std::shared_ptr<MotionState> &state) {
        QWidget *widget=state->widget;
        if(stopping || samplingDepth || frostedControlMotionSamplingActive() || frostedSamplingActive() || !widget || !widget->isVisible() || widget->isMinimized()) return;
        if(state->hovering || state->hoverQueued) return;
        if(state->animating) { if(state->effect) state->cachedClient=state->effect->frame();return; }
        QScopedValueRollback<int> guard(samplingDepth,samplingDepth+1);
        const HWND handle=reinterpret_cast<HWND>(widget->internalWinId());RECT client{};POINT origin{};
        if(!handle || !IsWindow(handle) || IsIconic(handle) || !GetClientRect(handle,&client) || !ClientToScreen(handle,&origin)) return;
        const qreal dpr=widget->devicePixelRatioF();const QSize pixels(client.right-client.left,client.bottom-client.top);
        if(pixels.isEmpty() || pixels.width()>16384 || pixels.height()>16384 || qint64(pixels.width())*pixels.height()>32*1024*1024) return;
        QImage image(pixels,QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(dpr);image.fill(Qt::transparent);
        { QPainter painter(&image);widget->render(&painter,QPoint(),QRegion(),QWidget::DrawWindowBackground|QWidget::DrawChildren); }
        // 关闭时按原 HWND 的物理区域裁切；不把客户区上沿误当成窗口外圆角。
        state->cachedClient=image;state->clientBounds=QRect(origin.x,origin.y,pixels.width(),pixels.height());
        if(provider) {
            QRect bounds;const QImage frame=provider(widget,&bounds);
            if(!frame.isNull() && frame.size()==bounds.size()) { state->cachedFull=frame;state->fullBounds=bounds; }
        }
        state->snapshotClock.start();
        widget->setProperty("maclightFrostedMotionCaptureCount",QVariant::fromValue<qulonglong>(++state->captures));
        widget->setProperty("maclightFrostedMotionCachedPixels",image.size());
    }
    void close(const std::shared_ptr<MotionState> &state) {
        QWidget *widget=state->widget;if(!widget) return;
        const HWND handle=reinterpret_cast<HWND>(widget->internalWinId());
        if(!state->effect || widget->graphicsEffect()!=state->effect) { state->animating=false;return; }
        const bool wasHovering=state->hovering;state->hovering=false;
        if((state->animating || wasHovering) && state->effect && !state->effect->frame().isNull()) {
            state->cachedClient=state->effect->frame();POINT origin{};
            if(handle && ClientToScreen(handle,&origin)) state->clientBounds=QRect(origin.x,origin.y,state->cachedClient.width(),state->cachedClient.height());
        }
        const qreal prior=state->progress;state->animating=false;if(state->effect) state->effect->setEnabled(false);
        widget->setProperty("maclightFrostedMotionState",QStringLiteral("hidden"));
        if(pendingWindows.contains(widget)) return;
        if(!settings.enabled || !settings.closeTail || !registered || qApp->applicationState()!=Qt::ApplicationActive || !handle || IsIconic(handle) || widget->isMinimized()) return;
        for(QWidget *ancestor=widget->parentWidget();ancestor;ancestor=ancestor->parentWidget()) if(ancestor->isWindow()) {
            const HWND parent=reinterpret_cast<HWND>(ancestor->internalWinId());
            if(ancestor->isMinimized() || (parent && IsIconic(parent))) return;
        }
        const bool complete=!wasHovering && prior>=1 && !state->cachedFull.isNull();const QImage image=complete ? state->cachedFull : state->cachedClient;const QRect bounds=complete ? state->fullBounds : state->clientBounds;
        if(image.isNull() || bounds.isEmpty()) { widget->setProperty("maclightFrostedTailState",QStringLiteral("no-cached-frame"));return; }
        cancelTails(reinterpret_cast<quintptr>(widget));
        auto tail=std::make_unique<VisualTail>(className,widget,image,bounds,settings.closeMs,prior,settings.startScale,complete);
        widget->setProperty("maclightFrostedTailError",quint32(tail->error));widget->setProperty("maclightFrostedTailVisible",tail->valid);
        widget->setProperty("maclightFrostedTailFullFrame",complete);widget->setProperty("maclightFrostedTailState",tail->valid ? QStringLiteral("closing") : QStringLiteral("failed"));
        if(tail->valid) { widget->setProperty("maclightFrostedTailHandle",QVariant::fromValue<qulonglong>(reinterpret_cast<quintptr>(tail->window)));tails.push_back(std::move(tail));timer->start(); }
    }
    void menuHover(const std::shared_ptr<MotionState> &state) {
        if(stopping || !settings.enabled || state->animating || state->hoverQueued || !state->widget || !state->widget->isVisible()
            || !state->effect || state->widget->graphicsEffect()!=state->effect || frostedSamplingActive() || frostedMotionSamplingActive()) return;
        state->pendingHoverBefore=state->hovering ? state->effect->frame() : state->cachedClient;state->hoverQueued=true;
        QTimer::singleShot(0,this,[this,state] {
            state->hoverQueued=false;QWidget *widget=state->widget;
            if(stopping || !widget || !widget->isVisible() || state->animating || !state->effect || widget->graphicsEffect()!=state->effect) return;
            const bool previousHover=state->hovering;const QImage oldTarget=state->cachedClient;
            state->hovering=false;state->effect->setEnabled(false);snapshot(state);
            const QImage next=state->cachedClient,before=state->pendingHoverBefore;
            if(previousHover && next==oldTarget) {
                state->hovering=true;state->effect->blend(state->hoverBefore,next,state->hoverProgress);return;
            }
            if(before.isNull() || next.isNull() || before.size()!=next.size() || !qFuzzyCompare(before.devicePixelRatioF(),next.devicePixelRatioF()) || before==next) {
                state->hoverProgress=1;widget->setProperty("maclightFrostedMenuHoverProgress",1.0);return;
            }
            state->hoverBefore=before;state->hoverProgress=0;state->hovering=true;state->hoverClock.start();state->effect->blend(before,next,0);
            widget->setProperty("maclightFrostedMenuHoverProgress",0.0);timer->start();
        });
    }
    void tick() {
        bool active=false;
        for(const auto &state:states) if(state->animating && state->widget) {
            const qreal value=qBound<qreal>(0,qreal(state->clock.elapsed())/settings.openMs,1);state->progress=eased(value);
            if(state->effect && state->widget->graphicsEffect()==state->effect) state->effect->animate(state->progress,settings.startScale);
            else { state->progress=1;state->animating=false; }
            state->widget->setProperty("maclightFrostedMotionProgress",state->progress);
            if(value>=1) { state->animating=false;state->widget->setProperty("maclightFrostedMotionState",QStringLiteral("settled"));queueSnapshot(state); }
            else active=true;
        }
        for(const auto &state:states) if(state->hovering && state->widget) {
            const qreal raw=qBound<qreal>(0,qreal(state->hoverClock.elapsed())/100,1);state->hoverProgress=eased(raw);
            if(state->effect && state->widget->graphicsEffect()==state->effect) state->effect->blend(state->hoverBefore,state->cachedClient,state->hoverProgress);
            else state->hovering=false;
            state->widget->setProperty("maclightFrostedMenuHoverProgress",state->hoverProgress);
            if(raw>=1) { state->hovering=false;queueSnapshot(state); } else active=true;
        }
        for(auto iterator=tails.begin();iterator!=tails.end();) {
            if(!(*iterator)->update()) iterator=tails.erase(iterator);
            else { if((*iterator)->owner) (*iterator)->owner->setProperty("maclightFrostedTailUploadCount",QVariant::fromValue((*iterator)->uploads));++iterator;active=true; }
        }
        if(!active) timer->stop();
    }
};
QPointer<Controller> controller;
}

bool installFrostedMotion(const QJsonObject &theme) {
    if(!guiThread() || QCoreApplication::closingDown()) return false;
    configureCurve(theme);
    if(controller) controller->configure(theme);else controller=new Controller(theme);return true;
}
void removeFrostedMotion() { if(guiThread() && controller) { Controller *old=controller;controller=nullptr;delete old; } }
bool attachFrostedMotion(QWidget *surface,qreal radius) { return guiThread() && controller && controller->attach(surface,radius); }
void detachFrostedMotion(QWidget *surface) { if(guiThread() && controller) controller->detach(surface); }
qreal frostedMotionProgress(QWidget *surface) { return guiThread() && controller ? controller->progress(surface) : 1; }
bool frostedMotionSamplingActive() { return samplingDepth>0 || frostedControlMotionSamplingActive(); }
qreal frostedMotionEasedProgress(qreal value) { return eased(value); }
quint64 prepareFrostedWindowTransition(QWidget *window,quint32 command) { return guiThread() && controller ? controller->prepareSystem(window,command) : 0; }
void completeFrostedWindowTransition(quint64 token) { if(token && guiThread() && controller) controller->completeSystem(token); }
void setFrostedMotionFrameProvider(const FrostedMotionFrameProvider &provider) { if(guiThread() && controller) controller->setProvider(provider); }
