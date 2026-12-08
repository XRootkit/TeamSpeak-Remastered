#include "FocusHierarchyAppearance.h"
#include "ShadowRasterizer.h"
#include "FrostedMaterial.h"
#include "FrostedMotion.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <QtCore/QEvent>
#include <QtCore/QCryptographicHash>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QtMath>
#include <QtGui/QPainter>
#include <QtGui/QRegion>
#include <QtGui/QWindow>
#include <QtWidgets/QAction>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace {
constexpr const char *OwnedProperty="maclightFocusHierarchyOwned";

bool guiThread() { return qApp && QThread::currentThread()==qApp->thread(); }
qreal opacity(const QJsonObject &object,const char *name,qreal fallback) {
    const qreal value=object.value(QLatin1String(name)).toDouble(fallback);
    return std::isfinite(value) ? qBound<qreal>(0,value,1) : fallback;
}
qreal distanceValue(const QJsonObject &object,const char *name,qreal fallback,qreal limit=64) {
    const qreal value=object.value(QLatin1String(name)).toDouble(fallback);
    return std::isfinite(value) ? qBound<qreal>(-limit,value,limit) : fallback;
}
struct Settings {
    bool enabled=true,diagnostics=false;
    qreal mainDim=.08,inactiveOverlay=.035;
    QColor inactiveColor{247,248,250};
    QColor shadowColor{0,0,0};
    qreal activeShadow=.05,inactiveShadow=.020,radius=72,spread=80,offsetX=0,offsetY=8,decay=.65,corner=16;
    qreal popupActive=.02,popupInactive=.01,popupRadius=22.5,popupSpread=28,popupOffsetX=0,popupOffsetY=8;
    explicit Settings(const QJsonObject &object) {
        enabled=object.value(QStringLiteral("enabled")).toBool(true);
        diagnostics=object.value(QStringLiteral("previewDiagnostics")).toBool(false);
        mainDim=opacity(object,"mainDimOpacity",.08);inactiveOverlay=opacity(object,"inactiveOverlayOpacity",.035);
        const QColor veilColor(object.value(QStringLiteral("inactiveOverlayColor")).toString(QStringLiteral("#F7F8FA")));
        if(veilColor.isValid()) inactiveColor=veilColor;
        const QJsonObject shadow=object.value(QStringLiteral("shadow")).toObject();
        const QColor color(shadow.value(QStringLiteral("color")).toString(QStringLiteral("#000000")));
        if(color.isValid()) shadowColor=color;
        activeShadow=opacity(shadow,"activeOpacity",.05);inactiveShadow=opacity(shadow,"inactiveOpacity",.020);
        // 影子后端的半径为三倍标准差；对应参考的小影模糊 15 与大影模糊 48。
        radius=qMax<qreal>(1,distanceValue(shadow,"radius",72,128));spread=qMax<qreal>(1,distanceValue(shadow,"spread",80,128));
        offsetX=distanceValue(shadow,"offsetX",0);offsetY=distanceValue(shadow,"offsetY",8);
        const QJsonObject popup=shadow.value(QStringLiteral("popup")).toObject();
        popupActive=opacity(popup,"activeOpacity",.02);popupInactive=opacity(popup,"inactiveOpacity",.01);
        popupRadius=qMax<qreal>(1,distanceValue(popup,"radius",22.5,128));popupSpread=qMax<qreal>(1,distanceValue(popup,"spread",28,128));
        popupOffsetX=distanceValue(popup,"offsetX",0);popupOffsetY=distanceValue(popup,"offsetY",8);
        decay=opacity(shadow,"depthDecay",.65);corner=qMax<qreal>(0,distanceValue(shadow,"fallbackCornerRadius",16,32));
    }
};

class Veil final : public QWidget {
public:
    Veil(QWidget *parent,const QString &name) : QWidget(parent) {
        setObjectName(name);setProperty(OwnedProperty,true);
        setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        setStyleSheet(QStringLiteral("QWidget#%1 { background: transparent; border: none; }").arg(name));
    }
    void display(const QColor &value) {
        const bool changed=tint!=value || (parentWidget() && geometry()!=parentWidget()->rect());
        tint=value;setProperty("maclightFocusOverlayAlpha",value.alpha());
        if(parentWidget()) setGeometry(parentWidget()->rect());
        if(value.alpha()) { raise();if(!isVisible()) show();if(changed) update(); }
        else if(isVisible()) hide();
    }
protected:
    void paintEvent(QPaintEvent *) override { if(tint.alpha()) { QPainter painter(this);painter.fillRect(rect(),tint); } }
private:
    QColor tint=Qt::transparent;
};

LRESULT CALLBACK shadowProcedure(HWND window,UINT message,WPARAM wparam,LPARAM lparam) {
    if(message==WM_NCHITTEST) return HTTRANSPARENT;
    if(message==WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if(message==WM_ERASEBKGND) return 1;
    if(message==WM_PAINT) { PAINTSTRUCT paint;BeginPaint(window,&paint);EndPaint(window,&paint);return 0; }
    return DefWindowProcW(window,message,wparam,lparam);
}

class NativeShadow final {
public:
    explicit NativeShadow(const QString &name) : className(name) {}
    ~NativeShadow() {
        if(hwnd && IsWindow(hwnd)) DestroyWindow(hwnd);
        if(dc && stock) SelectObject(dc,stock);
        if(bitmap) DeleteObject(bitmap);
        if(dc) DeleteDC(dc);
    }
    void hide() { if(hwnd) ShowWindow(hwnd,SW_HIDE); }
    void suppress() { error=0;stage=QStringLiteral("not-visible");outcome=QStringLiteral("hidden");hide(); }
    HWND handle() const { return hwnd; }
    DWORD lastError() const { return error; }
    QString lastStage() const { return stage; }
    QString state() const { return outcome; }
    bool uploadSucceeded() const { return uploaded; }
    quint64 uploadCount() const { return uploads; }
    quint64 positionCount() const { return positions; }
    QImage image() const { return sourceImage; }
    int nonZeroPixels() const { return sourceStats.nonZeroPixels; }
    int maximumAlpha() const { return sourceStats.maximumAlpha; }
    QString rasterError() const { return sourceStats.error; }
    bool update(QWidget *owner,const Settings &settings,qreal strength) {
        error=0;stage=QStringLiteral("begin");
        if(!ensureNativeResources()) return false;
        const HWND target=owner ? reinterpret_cast<HWND>(owner->internalWinId()) : nullptr;
        if(!hwnd || !dc || !target || !IsWindow(target)) return fail(QStringLiteral("owner-window"),ERROR_INVALID_WINDOW_HANDLE);
        if(!IsWindowVisible(target) || IsIconic(target)) { suppress();return false; }
        RECT frame{};SetLastError(0);
        if(!GetWindowRect(target,&frame)) return fail(QStringLiteral("window-bounds"),errorOr(ERROR_INVALID_WINDOW_HANDLE));
        const qint64 bodyWidth64=qint64(frame.right)-frame.left,bodyHeight64=qint64(frame.bottom)-frame.top;
        const qreal scale=owner->devicePixelRatioF();
        if(bodyWidth64<=0 || bodyHeight64<=0 || bodyWidth64>16384 || bodyHeight64>16384 || !std::isfinite(scale) || scale<=0)
            return fail(QStringLiteral("window-size"),ERROR_INVALID_PARAMETER);
        const int bodyWidth=int(bodyWidth64),bodyHeight=int(bodyHeight64);
        const qreal paddingPixels=(settings.spread+qAbs(settings.offsetX)+qAbs(settings.offsetY)+1)*scale;
        if(!std::isfinite(paddingPixels) || paddingPixels<0 || paddingPixels>8191
            || bodyWidth+2*paddingPixels+2>16384 || bodyHeight+2*paddingPixels+2>16384)
            return fail(QStringLiteral("pixel-scale-limit"),ERROR_INVALID_PARAMETER);
        const int pad=qMax(2,qCeil(paddingPixels));
        const int nextWidth=bodyWidth+2*pad,nextHeight=bodyHeight+2*pad;
        if(nextWidth>16384 || nextHeight>16384 || qint64(nextWidth)*nextHeight>32*1024*1024)
            return fail(QStringLiteral("image-limit"),ERROR_NOT_ENOUGH_MEMORY);
        const QRect bodyBounds(pad,pad,bodyWidth,bodyHeight);
        QRegion body;QByteArray shapeSignature;QString shapeKind;
        const ShapeResult shape=queryShape(target,bodyBounds,body,shapeSignature,shapeKind);
        if(shape==ShapeResult::Failed) return false;
        if(shape==ShapeResult::Empty) { suppress();stage=QStringLiteral("empty-owner-region");return false; }
        const qreal corner=qMin<qreal>(qMax<qreal>(0,owner->property("maclightSurfaceCornerRadius").isValid()
            ? owner->property("maclightSurfaceCornerRadius").toDouble() : settings.corner)*scale,qMin(bodyWidth,bodyHeight)/2.0);
        const QString key=QStringLiteral("%1/%2/%3/%4/%5/%6/%7/%8/%9/%10/%11/%12")
            .arg(nextWidth).arg(nextHeight).arg(scale,0,'g',12).arg(strength,0,'g',12).arg(corner,0,'g',12)
            .arg(settings.radius).arg(settings.spread).arg(settings.offsetX).arg(settings.offsetY).arg(settings.shadowColor.rgba())
            .arg(reinterpret_cast<quintptr>(target)).arg(QString::fromLatin1(shapeSignature));
        POINT destination{frame.left-pad,frame.top-pad};
        if(key!=cachedKey || !uploaded) {
            uploaded=false;
            ShadowRasterInput input;
            input.pixelSize=QSize(nextWidth,nextHeight);input.bodyBounds=bodyBounds;input.bodyRegion=body;
            input.color=settings.shadowColor;input.strength=strength;input.radiusPixels=settings.radius*scale;
            input.spreadPixels=settings.spread*scale;input.cornerPixels=corner;input.offsetPixels=QPointF(settings.offsetX*scale,settings.offsetY*scale);
            sourceStats=rasterizeShadow(input);sourceImage=sourceStats.image;
            if(!sourceStats.valid()) return fail(QStringLiteral("rasterize"),ERROR_INVALID_DATA);
            if(!copySource(sourceImage)) return false;
            POINT source{0,0};SIZE size{width,height};BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
            SetLastError(0);
            if(!UpdateLayeredWindow(hwnd,nullptr,&destination,&size,dc,&source,0,&blend,ULW_ALPHA))
                return fail(QStringLiteral("upload-layered-window"),errorOr(ERROR_GEN_FAILURE));
            uploaded=true;++uploads;cachedKey=key;
        }
        if(!uploaded) return fail(QStringLiteral("missing-upload"),ERROR_INVALID_DATA);
        const bool topmost=(GetWindowLongPtrW(target,GWL_EXSTYLE)&WS_EX_TOPMOST)!=0;
        if(bool(GetWindowLongPtrW(hwnd,GWL_EXSTYLE)&WS_EX_TOPMOST)!=topmost) {
            SetLastError(0);
            if(!SetWindowPos(hwnd,topmost ? HWND_TOPMOST : HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE))
                return fail(QStringLiteral("match-z-group"),errorOr(ERROR_GEN_FAILURE));
        }
        // 只定位辅助影子；原窗口、焦点和输入抓取不由本后端修改。
        RECT current{};
        const bool needsPosition=!GetWindowRect(hwnd,&current) || current.left!=destination.x || current.top!=destination.y
            || current.right-current.left!=width || current.bottom-current.top!=height || !IsWindowVisible(hwnd)
            || GetWindow(target,GW_HWNDNEXT)!=hwnd;
        if(needsPosition) {
            SetLastError(0);
            if(!SetWindowPos(hwnd,target,destination.x,destination.y,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW))
                return fail(QStringLiteral("position-shadow"),errorOr(ERROR_GEN_FAILURE));
            ++positions;
        }
        outcome=QStringLiteral("shown");stage=QStringLiteral("shown");
        owner->setProperty("maclightFocusShadowHandle",QVariant::fromValue<qulonglong>(reinterpret_cast<quintptr>(hwnd)));
        owner->setProperty("maclightFocusShadowBodyRect",bodyBounds);
        owner->setProperty("maclightFocusShadowStrength",strength);owner->setProperty("maclightFocusShadowDpr",scale);
        owner->setProperty("maclightFocusShadowRadius",settings.radius);owner->setProperty("maclightFocusShadowSpread",settings.spread);
        owner->setProperty("maclightFocusShadowOffset",QPointF(settings.offsetX,settings.offsetY));
        owner->setProperty("maclightFocusShadowShapeSource",shapeKind);
        owner->setProperty("maclightFocusShadowNativeBounds",QRect(frame.left,frame.top,bodyWidth,bodyHeight));
        return true;
    }
private:
    enum class ShapeResult { Ready,Empty,Failed };
    static DWORD errorOr(DWORD fallback) { const DWORD value=GetLastError();return value ? value : fallback; }
    bool ensureNativeResources() {
        if(hwnd && !IsWindow(hwnd)) { hwnd=nullptr;uploaded=false;cachedKey.clear(); }
        if(!hwnd) {
            SetLastError(0);
            hwnd=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,
                reinterpret_cast<LPCWSTR>(className.utf16()),L"",WS_POPUP,0,0,0,0,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            if(!hwnd) return fail(QStringLiteral("create-window"),errorOr(ERROR_NOT_ENOUGH_MEMORY));
            uploaded=false;cachedKey.clear();
        }
        // 只在原本的同步事件到来时补齐缺失资源；不自旋、不追加重试定时器或重复创建已有效的句柄。
        if(!dc) {
            SetLastError(0);dc=CreateCompatibleDC(nullptr);
            if(!dc) return fail(QStringLiteral("create-memory-dc"),errorOr(ERROR_NOT_ENOUGH_MEMORY));
        }
        return true;
    }
    bool fail(const QString &operation,DWORD code) {
        error=code ? code : ERROR_GEN_FAILURE;stage=operation;outcome=QStringLiteral("failed");hide();return false;
    }
    ShapeResult queryShape(HWND target,const QRect &bounds,QRegion &body,QByteArray &signature,QString &kind) {
        SetLastError(0);HRGN region=CreateRectRgn(0,0,0,0);
        if(!region) { fail(QStringLiteral("create-region"),errorOr(ERROR_NOT_ENOUGH_MEMORY));return ShapeResult::Failed; }
        SetLastError(0);const int type=GetWindowRgn(target,region);const DWORD regionError=GetLastError();
        if(type==ERROR) {
            DeleteObject(region);
            // 未声明窗口区域时，实际窗口矩形就是有效形状；明确记录该后备而非伪称区域查询成功。
            if(regionError) { fail(QStringLiteral("owner-region"),regionError);return ShapeResult::Failed; }
            body=QRegion(bounds);signature=QByteArrayLiteral("window-rect");kind=QStringLiteral("window-rect");return ShapeResult::Ready;
        }
        if(type==NULLREGION) { DeleteObject(region);return ShapeResult::Empty; }
        SetLastError(0);const DWORD bytes=GetRegionData(region,0,nullptr);
        if(bytes<sizeof(RGNDATAHEADER) || bytes>8*1024*1024) {
            const DWORD code=errorOr(ERROR_INVALID_DATA);DeleteObject(region);fail(QStringLiteral("region-size"),code);return ShapeResult::Failed;
        }
        try {
            std::vector<BYTE> data(bytes);auto *native=reinterpret_cast<RGNDATA *>(data.data());
            SetLastError(0);
            if(!GetRegionData(region,bytes,native)) {
                const DWORD code=errorOr(ERROR_INVALID_DATA);DeleteObject(region);fail(QStringLiteral("read-region"),code);return ShapeResult::Failed;
            }
            DeleteObject(region);region=nullptr;
            if(native->rdh.dwSize!=sizeof(RGNDATAHEADER) || native->rdh.iType!=RDH_RECTANGLES
                || quint64(native->rdh.nCount)*sizeof(RECT)>bytes-sizeof(RGNDATAHEADER)) {
                fail(QStringLiteral("region-data"),ERROR_INVALID_DATA);return ShapeResult::Failed;
            }
            const auto *rectangles=reinterpret_cast<const RECT *>(native->Buffer);
            QRegion precise;
            for(DWORD i=0;i<native->rdh.nCount;++i) {
                const RECT &rect=rectangles[i];
                precise+=QRect(rect.left+bounds.x(),rect.top+bounds.y(),rect.right-rect.left,rect.bottom-rect.top);
            }
            body=precise.intersected(bounds);kind=QStringLiteral("native-region");
            signature=QCryptographicHash::hash(QByteArray(reinterpret_cast<const char *>(data.data()),int(bytes)),QCryptographicHash::Sha256).toHex();
            return body.isEmpty() ? ShapeResult::Empty : ShapeResult::Ready;
        } catch(const std::bad_alloc &) {
            if(region) DeleteObject(region);fail(QStringLiteral("region-memory"),ERROR_NOT_ENOUGH_MEMORY);return ShapeResult::Failed;
        }
    }
    bool copySource(const QImage &image) {
        if(image.isNull() || image.format()!=QImage::Format_ARGB32_Premultiplied)
            return fail(QStringLiteral("source-format"),ERROR_INVALID_DATA);
        // 上传前独立校验预乘约束，不通过屏幕、窗口或 DIB 读回推断源图正确。
        for(int y=0;y<image.height();++y) {
            const auto *line=reinterpret_cast<const QRgb *>(image.constScanLine(y));
            for(int x=0;x<image.width();++x) {
                const int alpha=qAlpha(line[x]);
                if(qRed(line[x])>alpha || qGreen(line[x])>alpha || qBlue(line[x])>alpha)
                    return fail(QStringLiteral("source-premultiplied"),ERROR_INVALID_DATA);
            }
        }
        if(!allocate(image.width(),image.height())) return false;
        for(int y=0;y<height;++y) std::memcpy(static_cast<uchar *>(pixels)+size_t(y)*width*4,image.constScanLine(y),size_t(width)*4);
        return true;
    }
    bool allocate(int w,int h) {
        if(bitmap && w==width && h==height) return true;
        BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=w;info.bmiHeader.biHeight=-h;
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
        void *nextPixels=nullptr;SetLastError(0);HBITMAP next=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&nextPixels,nullptr,0);
        if(!next || !nextPixels) {
            const DWORD code=errorOr(ERROR_NOT_ENOUGH_MEMORY);if(next) DeleteObject(next);return fail(QStringLiteral("create-upload-dib"),code);
        }
        SetLastError(0);HGDIOBJ previous=SelectObject(dc,next);
        if(!previous || previous==HGDI_ERROR) {
            const DWORD code=errorOr(ERROR_INVALID_HANDLE);DeleteObject(next);return fail(QStringLiteral("select-upload-dib"),code);
        }
        if(!stock) stock=previous;
        if(bitmap) DeleteObject(bitmap);
        bitmap=next;pixels=nextPixels;width=w;height=h;return true;
    }
    QString className,cachedKey,stage=QStringLiteral("not-created"),outcome=QStringLiteral("not-created");
    HWND hwnd=nullptr;HDC dc=nullptr;HGDIOBJ stock=nullptr;HBITMAP bitmap=nullptr;
    void *pixels=nullptr;int width=0,height=0;DWORD error=0;bool uploaded=false;quint64 uploads=0,positions=0;
    QImage sourceImage;ShadowRasterResult sourceStats;
};

QWidget *parentWindow(QWidget *widget) {
    if(auto *menu=qobject_cast<QMenu *>(widget)) {
        QMenu *fallback=qobject_cast<QMenu *>(menu->parentWidget());
        if(QAction *action=menu->menuAction()) for(QWidget *item:action->associatedWidgets()) if(auto *parent=qobject_cast<QMenu *>(item)) {
            if(parent==menu) continue;
            if(parent->isVisible() && parent->activeAction()==action) return parent;
            if(!fallback || parent->isVisible()) fallback=parent;
        }
        if(fallback) return fallback;
    }
    if(QWidget *parent=widget->parentWidget()) if(parent->window()!=widget) return parent->window();
    if(QWidget *proxy=widget->focusProxy()) if(proxy->window()!=widget) return proxy->window();
    QWindow *transient=widget->windowHandle() ? widget->windowHandle()->transientParent() : nullptr;
    if(transient) for(QWidget *candidate:QApplication::topLevelWidgets()) if(candidate->windowHandle()==transient) return candidate;
    return nullptr;
}
bool ancestorWindow(QWidget *ancestor,QWidget *leaf) {
    QSet<QWidget *> visited;
    for(QWidget *window=leaf;window && !visited.contains(window);window=parentWindow(window)) {
        if(window==ancestor) return true;visited.insert(window);
    }
    return false;
}
int distanceFromLeaf(QWidget *owner,QWidget *leaf) {
    QSet<QWidget *> visited;int distance=0;
    for(QWidget *window=leaf;window && !visited.contains(window);window=parentWindow(window),++distance) {
        if(window==owner) return distance;visited.insert(window);
    }
    return 0;
}
bool eligible(QWidget *window) {
    if(!window || !window->isWindow() || window->property(OwnedProperty).toBool()
        || window->inherits("QAlphaWidget") || window->inherits("QRollEffect")) return false;
    return qobject_cast<QDialog *>(window) || window->windowType()==Qt::Popup || window->windowType()==Qt::ToolTip;
}

struct WindowState { QPointer<QWidget> widget;std::unique_ptr<NativeShadow> shadow;QPointer<Veil> wash;QVariant originalMaterialPaint; };
class Controller final : public QObject {
public:
    explicit Controller(const QJsonObject &object) : QObject(qApp),settings(object) {
        setObjectName(QStringLiteral("maclightFocusHierarchyAppearance"));
        className=QStringLiteral("MacLightFocusShadow_%1_%2").arg(GetCurrentProcessId()).arg(reinterpret_cast<quintptr>(&shadowProcedure),0,16);
        WNDCLASSW type{};type.lpfnWndProc=shadowProcedure;type.hInstance=GetModuleHandleW(nullptr);
        type.lpszClassName=reinterpret_cast<LPCWSTR>(className.utf16());
        SetLastError(0);const ATOM atom=RegisterClassW(&type);const DWORD registrationCode=GetLastError();
        registered=atom!=0 || registrationCode==ERROR_CLASS_ALREADY_EXISTS;
        registrationError=registered ? 0 : registrationCode ? registrationCode : ERROR_GEN_FAILURE;
        qApp->installEventFilter(this);connect(qApp,&QCoreApplication::aboutToQuit,this,[this] { shutdown(); });schedule();
    }
    ~Controller() override { shutdown();if(registered) UnregisterClassW(reinterpret_cast<LPCWSTR>(className.utf16()),GetModuleHandleW(nullptr)); }
    void configure(const QJsonObject &object) { settings=Settings(object);schedule(); }
    QColor veil(QWidget *window) const { return veilCache.value(window,QColor(Qt::transparent)); }
    QImage shadowImage(QWidget *window) const { const auto state=windows.value(window);return state && state->shadow ? state->shadow->image() : QImage(); }
protected:
    bool eventFilter(QObject *object,QEvent *event) override {
        auto *widget=qobject_cast<QWidget *>(object);
        if(stopping || !widget || widget->property(OwnedProperty).toBool()) return false;
        // 已关闭时不再随移动、缩放等事件重复同步，避免拖动窗口时逐帧重绘
        if(!settings.enabled && windows.isEmpty() && scrims.isEmpty()) return false;
        switch(event->type()) {
        case QEvent::Show:case QEvent::Hide:case QEvent::Move:case QEvent::Resize:case QEvent::WindowActivate:case QEvent::WindowDeactivate:
        case QEvent::WindowStateChange:case QEvent::WinIdChange:case QEvent::ParentChange:case QEvent::ScreenChangeInternal:case QEvent::ZOrderChange:
            if(widget->isWindow() || windows.contains(widget) || scrims.contains(widget)) schedule();break;
        default:break;
        }
        return false;
    }
private:
    Settings settings;
    QString className;bool registered=false,queued=false,synchronizing=false,stopping=false;
    DWORD registrationError=0;
    QHash<QWidget *,std::shared_ptr<WindowState>> windows;
    QHash<QWidget *,QPointer<Veil>> scrims;
    QHash<QWidget *,QColor> veilCache;
    void schedule() {
        if(stopping || queued || QCoreApplication::closingDown()) return;
        queued=true;QTimer::singleShot(0,this,[this] { queued=false;synchronize(); });
    }
    void setVeil(QWidget *window,const QColor &color) {
        if(veilCache.value(window,QColor(Qt::transparent))==color) return;
        if(color.alpha()) veilCache.insert(window,color);else veilCache.remove(window);
        const HWND handle=reinterpret_cast<HWND>(window->internalWinId());
        if(handle && IsWindow(handle)) RedrawWindow(handle,nullptr,nullptr,RDW_INVALIDATE|RDW_FRAME|RDW_NOERASE);
    }
    void synchronize() {
        if(stopping || synchronizing || QCoreApplication::closingDown()) return;
        QScopedValueRollback<bool> guard(synchronizing,true);
        const auto tops=QApplication::topLevelWidgets();QSet<QWidget *> wanted,mains;
        QWidget *active=QApplication::activeWindow(),*leaf=QApplication::activePopupWidget();if(!leaf) leaf=active;
        for(QWidget *window:tops) if(qobject_cast<QMainWindow *>(window) && window->inherits("MainWindow")) mains.insert(window);
        for(QWidget *main:mains) {
            bool dim=false;int modalCount=0;
            for(QWidget *window:tops) if(window->isVisible() && qobject_cast<QDialog *>(window)) {
                const bool owned=ancestorWindow(main,window),applicationModal=window->windowModality()==Qt::ApplicationModal;
                if(window->isModal() && (owned || applicationModal)) { ++modalCount;dim=true; }
                if(window==active && owned) dim=true;
            }
            QColor tint(0,0,0);tint.setAlpha(settings.enabled && dim ? qRound(settings.mainDim*255) : 0);
            Veil *scrim=scrims.value(main);
            if(!scrim && tint.alpha()) {
                scrim=new Veil(main,QStringLiteral("maclightMainFocusScrim"));scrims.insert(main,scrim);
                connect(main,&QObject::destroyed,this,[this,main] { scrims.remove(main);veilCache.remove(main); });
            }
            if(scrim) scrim->display(tint);
            main->setProperty("maclightMainDimAlpha",tint.alpha());main->setProperty("maclightFocusModalCount",modalCount);setVeil(main,tint);
        }
        for(QWidget *window:tops) if(settings.enabled && eligible(window)) {
            wanted.insert(window);auto state=windows.value(window);
            if(!state) {
                state=std::make_shared<WindowState>();state->widget=window;
                windows.insert(window,state);
                if(qobject_cast<QDialog *>(window)) {
                    state->originalMaterialPaint=window->property("maclightFrostedPaintSurface");
                    window->setProperty("maclightFrostedPaintSurface",true);
                    attachFrostedSurface(window,FrostedRole::Dialog,window->parentWidget());
                    attachFrostedMotion(window,16);
                }
                connect(window,&QObject::destroyed,this,[this,window] { windows.remove(window);veilCache.remove(window); });
            }
            const bool visible=settings.enabled && window->isVisible() && !window->isMinimized();
            const bool isDialog=qobject_cast<QDialog *>(window)!=nullptr;
            const bool activeWindow=window==active || window==leaf || window->isActiveWindow() || window->windowType()==Qt::ToolTip;
            const int depth=distanceFromLeaf(window,leaf);
            QColor tint=settings.inactiveColor;tint.setAlpha(visible && isDialog && !activeWindow ? qRound(settings.inactiveOverlay*255) : 0);
            if(isDialog && !state->wash && tint.alpha()) state->wash=new Veil(window,QStringLiteral("maclightInactiveFocusVeil"));
            if(state->wash) state->wash->display(tint);setVeil(window,tint);
            window->setProperty("maclightInactiveOverlayAlpha",tint.alpha());window->setProperty("maclightFocusDepth",depth);
            Settings shadowSettings=settings;
            if(!isDialog || window->windowType()==Qt::Popup || window->windowType()==Qt::ToolTip || qobject_cast<QMenu *>(window)
                || window->property("maclightToolbarPopup").toBool()) {
                shadowSettings.activeShadow=settings.popupActive;shadowSettings.inactiveShadow=settings.popupInactive;
                shadowSettings.radius=settings.popupRadius;shadowSettings.spread=settings.popupSpread;
                shadowSettings.offsetX=settings.popupOffsetX;shadowSettings.offsetY=settings.popupOffsetY;
            }
            const qreal strength=(activeWindow ? shadowSettings.activeShadow : shadowSettings.inactiveShadow)*std::pow(settings.decay,depth);
            if(registered && visible && strength>0 && !state->shadow) state->shadow=std::make_unique<NativeShadow>(className);
            if(state->shadow) {
                const bool attempted=visible && strength>0;
                if(!attempted) state->shadow->suppress();
                const bool updated=attempted && state->shadow->update(window,shadowSettings,strength);
                if(!updated) state->shadow->hide();
                window->setProperty("maclightFocusShadowVisible",updated);window->setProperty("maclightFocusShadowError",quint32(state->shadow->lastError()));
                window->setProperty("maclightFocusShadowState",state->shadow->state());
                window->setProperty("maclightFocusShadowStage",state->shadow->lastStage());
                window->setProperty("maclightFocusShadowUploadSucceeded",state->shadow->uploadSucceeded());
                window->setProperty("maclightFocusShadowUploadCount",QVariant::fromValue<qulonglong>(state->shadow->uploadCount()));
                window->setProperty("maclightFocusShadowPositionCount",QVariant::fromValue<qulonglong>(state->shadow->positionCount()));
                window->setProperty("maclightFocusShadowRenderer",QStringLiteral("cpu-sdf-erfc-premultiplied"));
                window->setProperty("maclightFocusShadowBackend",QStringLiteral("win32-update-layered-window"));
                window->setProperty("maclightFocusShadowNonZeroPixels",state->shadow->nonZeroPixels());
                window->setProperty("maclightFocusShadowMaximumAlpha",state->shadow->maximumAlpha());
                window->setProperty("maclightFocusShadowRasterError",state->shadow->rasterError());
                window->setProperty("maclightFocusShadowSourceImage",settings.diagnostics ? QVariant::fromValue(state->shadow->image()) : QVariant());
            } else {
                window->setProperty("maclightFocusShadowVisible",false);
                window->setProperty("maclightFocusShadowState",visible && !registered ? QStringLiteral("failed") : QStringLiteral("hidden"));
                window->setProperty("maclightFocusShadowStage",visible && !registered ? QStringLiteral("register-shadow-class") : QStringLiteral("not-created"));
                window->setProperty("maclightFocusShadowError",quint32(visible && !registered ? registrationError : 0));
                window->setProperty("maclightFocusShadowUploadSucceeded",false);
                window->setProperty("maclightFocusShadowUploadCount",QVariant::fromValue<qulonglong>(0));
            }
        }
        for(auto it=windows.begin();it!=windows.end();) {
            if(!wanted.contains(it.key()) || !it.value()->widget) {
                if(it.value()->widget && qobject_cast<QDialog *>(it.value()->widget)) {
                    it.value()->widget->setProperty("maclightFrostedPaintSurface",it.value()->originalMaterialPaint);
                    detachFrostedMotion(it.value()->widget);detachFrostedSurface(it.value()->widget);
                }
                if(it.value()->wash) delete it.value()->wash;
                if(it.value()->widget) setVeil(it.value()->widget,Qt::transparent);
                it=windows.erase(it);
            } else ++it;
        }
    }
    void shutdown() {
        if(stopping) return;stopping=true;
        if(qApp) qApp->removeEventFilter(this);
        if(!QCoreApplication::closingDown()) {
            for(auto it=veilCache.cbegin();it!=veilCache.cend();++it) if(it.key()) {
                const HWND handle=reinterpret_cast<HWND>(it.key()->internalWinId());if(handle && IsWindow(handle)) RedrawWindow(handle,nullptr,nullptr,RDW_INVALIDATE|RDW_FRAME|RDW_NOERASE);
            }
            for(const auto &state:windows) {
                if(state->wash) delete state->wash;
                if(state->widget) {
                    if(qobject_cast<QDialog *>(state->widget)) {
                        state->widget->setProperty("maclightFrostedPaintSurface",state->originalMaterialPaint);
                        detachFrostedMotion(state->widget);detachFrostedSurface(state->widget);
                    }
                    state->widget->setProperty("maclightFocusShadowVisible",false);state->widget->setProperty("maclightFocusShadowHandle",QVariant());
                    state->widget->setProperty("maclightFocusShadowSourceImage",QVariant());state->widget->setProperty("maclightInactiveOverlayAlpha",0);
                    state->widget->setProperty("maclightFocusShadowState",QStringLiteral("removed"));
                    state->widget->setProperty("maclightFocusShadowStage",QStringLiteral("removed"));
                    state->widget->setProperty("maclightFocusShadowUploadSucceeded",false);
                }
            }
            for(auto it=scrims.cbegin();it!=scrims.cend();++it) {
                if(it.value()) delete it.value();if(it.key()) it.key()->setProperty("maclightMainDimAlpha",0);
            }
        }
        veilCache.clear();scrims.clear();windows.clear();
    }
};
QPointer<Controller> controller;
}

bool installFocusHierarchyAppearance(const QJsonObject &settings) {
    if(!guiThread() || QCoreApplication::closingDown()) return false;
    if(controller) controller->configure(settings);else controller=new Controller(settings);
    return true;
}
void removeFocusHierarchyAppearance() { if(guiThread() && controller) delete controller; }
QColor focusHierarchyWindowVeil(QWidget *window) {
    return guiThread() && !QCoreApplication::closingDown() && controller ? controller->veil(window) : QColor(Qt::transparent);
}
QImage focusHierarchyShadowImage(QWidget *window) {
    return guiThread() && !QCoreApplication::closingDown() && controller ? controller->shadowImage(window) : QImage();
}
