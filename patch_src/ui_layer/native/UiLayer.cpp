// 独立展示层：只处理原控件的样式、图像和窗口边框，不接管原动作与参数。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "FocusHierarchyAppearance.h"
#include "PresentationLayout.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <cstring>
#include <algorithm>
#include <cmath>
#include <QtWidgets/QApplication>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QProxyStyle>
#include <QtWidgets/QStyleFactory>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QToolBar>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QLabel>
#include <QtWidgets/QTextEdit>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QAction>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QStyleOption>
#include <QtWidgets/QLayout>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QTreeView>
#include <QtWidgets/QStyledItemDelegate>
#include <QtWidgets/QGroupBox>
#include <QtSvg/QSvgRenderer>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QResource>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QEvent>
#include <QtCore/QElapsedTimer>
#include <QtCore/QThread>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonArray>
#include <QtCore/QMetaEnum>
#include <QtCore/QCryptographicHash>
#include <QtCore/QSet>
#include <QtCore/QHash>
#include <QtCore/QSharedPointer>
#include <QtCore/QScopedValueRollback>
#include <QtGui/QPalette>
#include <QtGui/QTextDocument>
#include <QtGui/QFont>
#include <QtGui/QIcon>
#include <QtGui/QKeySequence>
#include <QtGui/QImage>
#include <QtGui/QPixmap>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QFontDatabase>
#include <QtGui/QIconEngine>
#include <QtGui/QScreen>
#include <QtGui/QTextFrame>
#include <QtGui/QTextTable>
#include <QtGui/QWindow>
#include <QtGui/5.15.2/QtGui/qpa/qplatformnativeinterface.h>
#include "UiDisplay.h"
#include "DpiBootstrap.h"
#include "ToolbarPopup.h"
#include "UserListAppearance.h"
#include "StatusIconAppearance.h"
#include "WorkspaceLayout.h"
#include "ThemeEngine.h"
#include "ReadableText.h"
#include "StatusBadgeIcons.h"
#include "CompactProfileAppearance.h"
#include "ConversationActions.h"
#include "InfoIconAppearance.h"
#include "SurfaceAppearance.h"
#include "BackgroundAppearance.h"
#include "SettingsAppearance.h"
#include "BookmarkAppearance.h"
#ifdef MACLIGHT_DEV_PROBE
#include "DevProbe.h"
#endif
#include "LocalizationAppearance.h"
#include "FrostedMaterial.h"
#include "FrostedMotion.h"
#include "FrostedCaret.h"
#include "FrostedControlMotion.h"
#include <QtGui/QAbstractTextDocumentLayout>
#include <QtGui/QTextBlock>
#include <QtGui/QTextLayout>
#include <QtWidgets/QScrollBar>

Q_DECLARE_METATYPE(QMargins)

namespace {
constexpr UINT_PTR FrameSubclassId = 0x54533555;
struct Appearance {
    QColor window{241,242,244},text{55,68,81},accent{127,158,181},selection{231,237,242};
    QColor surface{247,248,250},disabled{167,178,188},border{216,222,228};
    QColor captionTop{248,249,250},captionBottom{238,240,243},captionIcon{127,137,149};
    QString captionFamily=QStringLiteral("Microsoft YaHei UI");
    int titleHeight=42;
} appearance;
// 仅缓存本程序非客户区的绘制目标，尺寸稳定时复用；不截取桌面或客户区。
struct CaptionBuffer {
    HDC dc=nullptr;HBITMAP bitmap=nullptr;HGDIOBJ previous=nullptr;int width=0,height=0;
    QImage preview;QSize previewSize;qint64 previewKey=0;
    ~CaptionBuffer() { release(); }
    void release() { if(dc && previous) SelectObject(dc,previous);if(bitmap) DeleteObject(bitmap);if(dc) DeleteDC(dc);dc=nullptr;bitmap=nullptr;previous=nullptr;width=height=0; }
    bool ensure(int w,int h) {
        if(dc && w<=width && h<=height) return true;
        w=qMax(w,width);h=qMax(h,height);
        if(w<=0 || h<=0 || w>8192 || h>8192 || qint64(w)*h>16*1024*1024) return false;
        release();dc=CreateCompatibleDC(nullptr);if(!dc) return false;
        BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=w;info.bmiHeader.biHeight=-h;
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
        void *pixels=nullptr;bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
        if(!bitmap || !pixels) { release();return false; }
        previous=SelectObject(dc,bitmap);if(!previous || previous==HGDI_ERROR) { previous=nullptr;release();return false; }
        width=w;height=h;return true;
    }
};
QHash<quintptr,QSharedPointer<CaptionBuffer>> captionBuffers;
QSharedPointer<CaptionBuffer> captionBuffer(HWND hwnd) {
    auto &buffer=captionBuffers[reinterpret_cast<quintptr>(hwnd)];
    if(!buffer) buffer=QSharedPointer<CaptionBuffer>::create();return buffer;
}
COLORREF gdiColor(const QColor &color) { return RGB(color.red(),color.green(),color.blue()); }
QString readText(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

// 只翻译绘制副本；下拉列表的索引、模型数据和导航名称仍由原客户端持有。
QString displayText(const QString &text,const QWidget *widget) {
    bool navigation=false,mode=false,capture=false;
    for(const QWidget *ancestor=widget;ancestor;ancestor=ancestor->parentWidget()) {
        if(const auto *list=qobject_cast<const QListWidget *>(ancestor)) navigation=navigation || (list->count()==13 && list->item(0)->text()==QStringLiteral("基本设置") && list->item(3)->text()==QStringLiteral("输入"));
        if(const auto *combo=qobject_cast<const QComboBox *>(ancestor)) mode=mode || (combo->count()==3 && combo->itemText(0)==QStringLiteral("Automatic") && combo->itemText(1)==QStringLiteral("Volume Gate") && combo->itemText(2)==QStringLiteral("Hybrid"));
        capture=capture || ancestor->inherits("CaptureSoundSetupDialog");
    }
    if(navigation && text==QStringLiteral("myTeamSpeak")) return QStringLiteral("我的账号");
    if(mode && capture) {
        if(text==QStringLiteral("Automatic")) return QStringLiteral("自动");
        if(text==QStringLiteral("Volume Gate")) return QStringLiteral("音量门限");
        if(text==QStringLiteral("Hybrid")) return QStringLiteral("混合");
    }
    return text;
}

UINT windowDpi(HWND hwnd) {
    using DpiFunction=UINT (WINAPI *)(HWND);
    static const auto query=reinterpret_cast<DpiFunction>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"GetDpiForWindow"));
    if(query) { const UINT dpi=query(hwnd); if(dpi) return dpi; }
    HDC dc=GetDC(hwnd);
    const UINT dpi=dc ? GetDeviceCaps(dc,LOGPIXELSX) : 96;
    if(dc) ReleaseDC(hwnd,dc);
    return dpi ? dpi : 96;
}
int windowMetric(HWND hwnd,int index) {
    using MetricFunction=int (WINAPI *)(int,UINT);
    static const auto query=reinterpret_cast<MetricFunction>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"GetSystemMetricsForDpi"));
    return query ? query(index,windowDpi(hwnd)) : GetSystemMetrics(index);
}

qreal windowUiRatio(HWND hwnd) {
    QWidget *widget=QWidget::find(reinterpret_cast<WId>(hwnd));
    return widget ? widget->devicePixelRatioF() : qreal(windowDpi(hwnd))/96.0;
}
int uiPixels(HWND hwnd,int logical) { return qRound(logical*windowUiRatio(hwnd)); }
int captionHeight(HWND hwnd) { return uiPixels(hwnd,appearance.titleHeight); }

// 标题、边线和按钮使用与客户区相同的焦点色罩，仅混色，不改变原字体、命中或窗口动作。
QColor hierarchyCaptionColor(HWND hwnd,const QColor &base) {
    const QColor veil=focusHierarchyWindowVeil(QWidget::find(reinterpret_cast<WId>(hwnd)));
    if(!veil.isValid() || veil.alpha()==0) return base;
    const int alpha=veil.alpha(), inverse=255-alpha;
    return QColor((base.red()*inverse+veil.red()*alpha+127)/255,
                  (base.green()*inverse+veil.green()*alpha+127)/255,
                  (base.blue()*inverse+veil.blue()*alpha+127)/255,base.alpha());
}

void updateRoundedFrame(HWND hwnd) {
    // 优先使用系统合成器的圆角（Windows 11 / Server 2025 起支持，边缘有抗锯齿）；
    // 旧系统不支持时才退回窗口区域裁切（区域裁切没有抗锯齿，边缘会有锯齿）。
    const int preference=2;   // DWMWCP_ROUND
    if(SUCCEEDED(DwmSetWindowAttribute(hwnd,33 /* DWMWA_WINDOW_CORNER_PREFERENCE */,&preference,sizeof(preference)))) {
        // 之前（或系统圆角尚未就绪时）设置过的区域裁切一律清除，否则锯齿边仍会盖在系统圆角之上
        RECT box{};
        if(GetWindowRgnBox(hwnd,&box)>NULLREGION) SetWindowRgn(hwnd,nullptr,TRUE);
        RemovePropW(hwnd,L"TS3MacLightRegion"); RemovePropW(hwnd,L"TS3MacLightRegionRatio");
        const COLORREF border=RGB(appearance.border.red(),appearance.border.green(),appearance.border.blue());
        DwmSetWindowAttribute(hwnd,34 /* DWMWA_BORDER_COLOR */,&border,sizeof(border));
        return;
    }
    RECT rectangle{};
    if(!GetWindowRect(hwnd,&rectangle)) return;
    const int width=rectangle.right-rectangle.left,height=rectangle.bottom-rectangle.top;
    const bool maximized=IsZoomed(hwnd)!=FALSE;
    const quintptr stamp=(static_cast<quintptr>(width)&0xFFFF) | ((static_cast<quintptr>(height)&0x7FFF)<<16) | (static_cast<quintptr>(maximized)<<31);
    const QWidget *widget=QWidget::find(reinterpret_cast<WId>(hwnd));
    const int radius=qobject_cast<const QDialog *>(widget) ? 16 : 12;
    const quintptr ratioStamp=qRound(windowUiRatio(hwnd)*1000)*64+radius;
    if(reinterpret_cast<quintptr>(GetPropW(hwnd,L"TS3MacLightRegion"))==stamp && reinterpret_cast<quintptr>(GetPropW(hwnd,L"TS3MacLightRegionRatio"))==ratioStamp) return;
    SetPropW(hwnd,L"TS3MacLightRegion",reinterpret_cast<HANDLE>(stamp));
    SetPropW(hwnd,L"TS3MacLightRegionRatio",reinterpret_cast<HANDLE>(ratioStamp));
    const int curve=uiPixels(hwnd,radius*2);
    HRGN region=maximized ? nullptr : CreateRoundRectRgn(0,0,width+1,height+1,curve,curve);
    if(!SetWindowRgn(hwnd,region,TRUE) && region) DeleteObject(region);
}

void captionButtons(HWND hwnd,const RECT &windowRect,int border,int bottom,RECT (&rectangles)[3]) {
    const int side=windowMetric(hwnd,SM_CXFRAME)+windowMetric(hwnd,SM_CXPADDEDBORDER);
    TITLEBARINFOEX info{}; info.cbSize=sizeof(info);
    SendMessageW(hwnd,WM_GETTITLEBARINFOEX,0,reinterpret_cast<LPARAM>(&info));
    const int indices[3]={2,3,5};
    const LONG_PTR flags=GetWindowLongPtrW(hwnd,GWL_STYLE);
    int right=windowRect.right-windowRect.left-side;
    for(int i=2;i>=0;--i) {
        const bool visible=i==2 ? (flags&WS_SYSMENU)!=0 : i==1 ? (flags&WS_MAXIMIZEBOX)!=0 : (flags&WS_MINIMIZEBOX)!=0;
        if(!visible) continue;
        RECT r=info.rgrect[indices[i]];
        if(r.right>r.left && !(info.rgstate[indices[i]] & STATE_SYSTEM_INVISIBLE)) {
            // 可访问性返回的屏幕坐标在 WM_MOVE 期间可能滞后；只取原生宽度并锚定当前窗口右侧。
            const int width=qBound(1,int(r.right-r.left),qMax(1,int(windowRect.right-windowRect.left)/2));
            r=RECT{right-width,border,right,bottom};
        } else r=RECT{right-windowMetric(hwnd,SM_CXSIZE),border,right,bottom};
        rectangles[i]=r; right=r.left;
    }
}

RECT captionHelpRectangle(HWND hwnd,const RECT &windowRect,int border,int bottom) {
    RECT result{};
    if(!(GetWindowLongPtrW(hwnd,GWL_EXSTYLE)&WS_EX_CONTEXTHELP)) return result;
    TITLEBARINFOEX info{}; info.cbSize=sizeof(info);
    SendMessageW(hwnd,WM_GETTITLEBARINFOEX,0,reinterpret_cast<LPARAM>(&info));
    if(info.rgstate[4]&STATE_SYSTEM_INVISIBLE) return result;
    result=info.rgrect[4];
    const int width=result.right>result.left ? int(result.right-result.left) : windowMetric(hwnd,SM_CXSIZE);
    RECT buttons[3]{};captionButtons(hwnd,windowRect,border,bottom,buttons);
    LONG right=windowRect.right-windowRect.left-windowMetric(hwnd,SM_CXFRAME)-windowMetric(hwnd,SM_CXPADDEDBORDER);
    for(const auto &button:buttons) if(button.right>button.left) right=qMin(right,button.left);
    result=RECT{right-width,border,right,bottom};
    return result;
}

int captionButtonAt(HWND hwnd,LPARAM position) {
    RECT frame{};
    if(!GetWindowRect(hwnd,&frame)) return -1;
    const POINT point{static_cast<short>(LOWORD(position))-frame.left,static_cast<short>(HIWORD(position))-frame.top};
    const int border=IsZoomed(hwnd) ? windowMetric(hwnd,SM_CYFRAME) : windowMetric(hwnd,SM_CYFRAME)+windowMetric(hwnd,SM_CXPADDEDBORDER);
    RECT rectangles[3]{};
    captionButtons(hwnd,frame,border,captionHeight(hwnd),rectangles);
    for(int index=0;index<3;++index) if(PtInRect(&rectangles[index],point)) return index;
    const RECT help=captionHelpRectangle(hwnd,frame,border,captionHeight(hwnd));
    if(PtInRect(&help,point)) return 3;
    return -1;
}

void paintCaption(HWND hwnd,HDC supplied);
void updateCaptionOverlay(HWND hwnd);
void destroyCaptionOverlay(HWND hwnd);
bool captionClosing=false;
bool captionRedrawLocked=false;   // 3.7.11：更换图标/标题期间暂停系统重画
struct CaptionTransition {
    qreal hover[4]{};
    qreal pressed[4]{};
    ULONGLONG updated=0;
};
QHash<quintptr,CaptionTransition> captionTransitions;
UINT_PTR captionAnimationTimer=0;

bool refreshCaptionHotFromCursor(HWND hwnd) {
    POINT point{};
    if(!GetCursorPos(&point)) return false;
    const int hot=captionButtonAt(hwnd,MAKELPARAM(point.x,point.y));
    if(hot>=0) SetPropW(hwnd,L"TS3MacLightHotButton",reinterpret_cast<HANDLE>(quintptr(hot+1)));
    else RemovePropW(hwnd,L"TS3MacLightHotButton");
    return true;
}

void removeCaptionTransition(HWND hwnd) {
    captionTransitions.remove(reinterpret_cast<quintptr>(hwnd));
    if(captionTransitions.isEmpty() && captionAnimationTimer) {
        KillTimer(nullptr,captionAnimationTimer);
        captionAnimationTimer=0;
    }
}

void CALLBACK animateCaption(HWND,UINT,UINT_PTR timer,DWORD) {
    if(captionClosing || timer!=captionAnimationTimer) return;
    bool pending=false;
    const ULONGLONG now=GetTickCount64();
    const auto keys=captionTransitions.keys();
    for(const auto key:keys) {
        const HWND hwnd=reinterpret_cast<HWND>(key);
        if(!IsWindow(hwnd)) { captionTransitions.remove(key);continue; }
        auto found=captionTransitions.find(key);
        if(found==captionTransitions.end()) continue;
        auto &transition=found.value();
        const qreal elapsed=qBound<qreal>(1,now-transition.updated,64);
        transition.updated=now;
        const bool enabled=IsWindowEnabled(hwnd) && IsWindowVisible(hwnd) && !IsIconic(hwnd);
        quintptr hot=enabled ? reinterpret_cast<quintptr>(GetPropW(hwnd,L"TS3MacLightHotButton")) : 0;
        const quintptr pressed=enabled ? reinterpret_cast<quintptr>(GetPropW(hwnd,L"TS3MacLightPressedButton")) : 0;
        if(pressed) {
            // 原系统按钮的同步跟踪循环可能直接消费鼠标移动；这里只查询位置更新绘制副本。
            if(refreshCaptionHotFromCursor(hwnd)) hot=reinterpret_cast<quintptr>(GetPropW(hwnd,L"TS3MacLightHotButton"));
        }
        bool empty=true;
        for(int index=0;index<4;++index) {
            const qreal hoverTarget=hot==quintptr(index+1) ? 1 : 0;
            const qreal pressTarget=pressed==quintptr(index+1) && hoverTarget>0 ? 1 : 0;
            auto advance=[](qreal value,qreal target,qreal delta) {
                return target>value ? qMin(target,value+delta) : qMax(target,value-delta);
            };
            transition.hover[index]=advance(transition.hover[index],hoverTarget,elapsed/100.0);
            transition.pressed[index]=advance(transition.pressed[index],pressTarget,elapsed/100.0);
            pending=pending || transition.hover[index]!=hoverTarget || transition.pressed[index]!=pressTarget;
            empty=empty && transition.hover[index]==0 && transition.pressed[index]==0;
        }
        // 按住时即使动画已稳定或已移出，也要继续采样；原系统跟踪过程可能不转发移动消息。
        pending=pending || pressed!=0;
        if(empty && !pressed) captionTransitions.remove(key);
        // 仅绘制，不发输入消息、不调用窗口动作，也不在此处理事件循环。
        paintCaption(hwnd,nullptr);
    }
    if(!pending && captionAnimationTimer) { KillTimer(nullptr,captionAnimationTimer);captionAnimationTimer=0; }
}

void beginCaptionTransition(HWND hwnd,int pressed=-1) {
    if(captionClosing) return;
    auto &transition=captionTransitions[reinterpret_cast<quintptr>(hwnd)];
    if(!transition.updated || !captionAnimationTimer) transition.updated=GetTickCount64();
    if(pressed>=0 && pressed<4) transition.pressed[pressed]=qMax<qreal>(transition.pressed[pressed],0.55);
    if(!captionAnimationTimer) captionAnimationTimer=SetTimer(nullptr,0,16,animateCaption);
}

qreal captionFeedback(HWND hwnd,int index,bool pressed) {
    const auto found=captionTransitions.constFind(reinterpret_cast<quintptr>(hwnd));
    if(found==captionTransitions.cend()) return 0;
    const qreal value=pressed ? found->pressed[index] : found->hover[index];
    return frostedMotionEasedProgress(value);
}

// 非客户区直接使用同一窗口的原生DPR材质；不抓取桌面或拉伸客户区截图。
QImage frameMaterialRegion(HWND hwnd,const QRect &rectangle,bool applyVeil=true) {
    QWidget *widget=QWidget::find(reinterpret_cast<WId>(hwnd));
    QImage full=frostedMaterialImage(widget);
    if(full.isNull() || rectangle.isEmpty()) return {};
    RECT native{};if(!GetWindowRect(hwnd,&native)) return {};
    const QSize expected(native.right-native.left,native.bottom-native.top);
    if(full.size()!=expected) {
        const auto buffer=captionBuffer(hwnd);
        if(buffer->previewKey!=full.cacheKey() || buffer->previewSize!=expected) {
            buffer->preview=full.scaled(expected,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
            buffer->preview.setDevicePixelRatio(1);buffer->previewKey=full.cacheKey();buffer->previewSize=expected;
        }
        // 尺寸变化时仅暂用现有磨砂底板，所有文字和SVG仍按新DPI原生绘制。
        full=buffer->preview;
    }
    if(!full.rect().contains(rectangle)) return {};
    QImage result=full.copy(rectangle);result.setDevicePixelRatio(1);
    QPainter painter(&result);painter.setRenderHint(QPainter::Antialiasing);
    // 灰色细边与内侧层次已在材质缓存中绘制，不再叠白色外框或分割光带。
    if(applyVeil) {
        const QColor veil=focusHierarchyWindowVeil(widget);
        if(veil.isValid() && veil.alpha()) painter.fillRect(result.rect(),veil);
    }
    return result;
}

bool paintFrameMaterial(HWND hwnd,HDC dc,const RECT &rectangle) {
    const QImage image=frameMaterialRegion(hwnd,QRect(rectangle.left,rectangle.top,rectangle.right-rectangle.left,rectangle.bottom-rectangle.top));
    if(image.isNull()) return false;
    BITMAPINFO bitmap{};bitmap.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth=image.width();bitmap.bmiHeader.biHeight=-image.height();
    bitmap.bmiHeader.biPlanes=1;bitmap.bmiHeader.biBitCount=32;bitmap.bmiHeader.biCompression=BI_RGB;
    return SetDIBitsToDevice(dc,rectangle.left,rectangle.top,image.width(),image.height(),0,0,0,image.height(),image.constBits(),&bitmap,DIB_RGB_COLORS)!=0;
}

// 主窗口和原生独立子窗口使用同一套 SVG；按实际设备像素绘制，不放大小位图。
QImage captionButtonImage(HWND hwnd,const RECT &rectangle,int index,int captionTop,int captionBottom) {
    const int width=rectangle.right-rectangle.left,height=rectangle.bottom-rectangle.top;
    if(width<=0 || height<=0) return QImage();
    const qreal hovered=captionFeedback(hwnd,index,false);
    const qreal pressed=captionFeedback(hwnd,index,true);
    const LONG_PTR flags=GetWindowLongPtrW(hwnd,GWL_STYLE);
    bool enabled=IsWindowEnabled(hwnd) && (index==0 ? (flags&WS_MINIMIZEBOX)!=0 : index==1 ? (flags&WS_MAXIMIZEBOX)!=0 : true);
    if(index==2) {
        HMENU menu=GetSystemMenu(hwnd,FALSE);
        const UINT state=menu ? GetMenuState(menu,SC_CLOSE,MF_BYCOMMAND) : UINT(-1);
        enabled=enabled && (state==UINT(-1) || !(state&(MF_DISABLED|MF_GRAYED)));
    }
    QImage image(width,height,QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&image);
    const QImage material=frameMaterialRegion(hwnd,QRect(rectangle.left,rectangle.top,width,height),false);
    const int span=qMax(1,captionBottom-captionTop-1);
    if(!material.isNull()) painter.drawImage(QPoint(),material);
    else for(int y=0;y<height;++y) {
        const int part=qBound<int>(0,rectangle.top+y-captionTop,span);
        const QColor color((appearance.captionTop.red()*(span-part)+appearance.captionBottom.red()*part)/span,
                           (appearance.captionTop.green()*(span-part)+appearance.captionBottom.green()*part)/span,
                           (appearance.captionTop.blue()*(span-part)+appearance.captionBottom.blue()*part)/span);
        painter.fillRect(0,y,width,1,color);
    }
    painter.setRenderHint(QPainter::Antialiasing,true);
    const qreal ratio=windowUiRatio(hwnd);
    if(index!=3) {
        // 3.7.6 方案 B（圆形）：浅底色圆形按钮，符号常显；悬停加深，悬停“关闭”变红配白色 ×。
        // 点击区仍是系统原生按钮矩形，只改变绘制，保证 Windows 的按下/松开判定正常。
        const ThemeColors &theme=themeColors();
        const bool available=index==0 ? (flags&WS_MINIMIZEBOX)!=0 : index==1 ? (flags&WS_MAXIMIZEBOX)!=0 : true;
        const bool usable=enabled && available;
        const qreal strength=usable ? qMax(hovered,pressed) : 0;
        const qreal side=qMax<qreal>(8,qMin<qreal>(26*ratio,qMin(width-6*ratio,height-8*ratio)));
        const QRectF circle((width-side)/2,(height-side)/2,side,side);
        const auto blend=[](const QColor &from,const QColor &to,qreal k) {
            return QColor::fromRgbF(from.redF()+(to.redF()-from.redF())*k,from.greenF()+(to.greenF()-from.greenF())*k,from.blueF()+(to.blueF()-from.blueF())*k);
        };
        const QColor closeRed(QStringLiteral("#E5534B"));
        // 底色由标题栏颜色混入少量文字色得到，深色、浅色主题下都与标题栏拉开对比
        const QColor base=blend(theme.frame,theme.text,theme.dark ? .13 : .12);
        const QColor hoverBase=blend(theme.frame,theme.text,theme.dark ? .24 : .22);
        QColor fill=index==2 ? blend(base,closeRed,strength) : blend(base,hoverBase,strength);
        if(pressed>0 && usable) fill=fill.darker(108);
        painter.setPen(QPen(index==2 && strength>.5 ? closeRed : theme.border,qMax<qreal>(.8,ratio*.8)));
        painter.setBrush(fill);
        // 窗口本身不提供该按钮时明显变淡；只是被模态窗口暂时禁用时轻微变淡
        if(!available) painter.setOpacity(.4); else if(!enabled) painter.setOpacity(.7);
        painter.drawEllipse(circle.adjusted(.5,.5,-.5,-.5));
        const QColor ink=index==2 && strength>.5 ? QColor(Qt::white) : blend(theme.text2,theme.text,strength);
        painter.setPen(QPen(ink,qMax<qreal>(1,1.25*ratio),Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        const QPointF c=circle.center();const qreal r=side*.19;
        if(index==0) painter.drawLine(QPointF(c.x()-r,c.y()),QPointF(c.x()+r,c.y()));
        else if(index==2) { painter.drawLine(QPointF(c.x()-r*.9,c.y()-r*.9),QPointF(c.x()+r*.9,c.y()+r*.9));painter.drawLine(QPointF(c.x()+r*.9,c.y()-r*.9),QPointF(c.x()-r*.9,c.y()+r*.9)); }
        else if(!IsZoomed(hwnd)) painter.drawRoundedRect(QRectF(c.x()-r*.9,c.y()-r*.9,r*1.8,r*1.8),1.2*ratio,1.2*ratio);
        else {
            // 还原：两个错开的方框
            painter.drawRoundedRect(QRectF(c.x()-r*.9,c.y()-r*.55,r*1.45,r*1.45),1*ratio,1*ratio);
            QPolygonF back;back<<QPointF(c.x()-r*.45,c.y()-r*.55)<<QPointF(c.x()-r*.45,c.y()-r*.95)<<QPointF(c.x()+r*.95,c.y()-r*.95)<<QPointF(c.x()+r*.95,c.y()+r*.45)<<QPointF(c.x()+r*.55,c.y()+r*.45);
            painter.drawPolyline(back);
        }
        painter.setOpacity(1);
        // 标题栏下方的分隔线贯穿按钮区（按钮覆盖层也画这一段，避免右上角断线）
        if(rectangle.bottom>=captionBottom && captionBottom-1>=rectangle.top) painter.fillRect(QRect(0,captionBottom-1-rectangle.top,width,1),appearance.border);
        const QColor veil=focusHierarchyWindowVeil(QWidget::find(reinterpret_cast<WId>(hwnd)));
        if(veil.isValid() && veil.alpha()>0) painter.fillRect(image.rect(),veil);
        painter.end();
        return image;
    }    const qreal circleSide=qMax<qreal>(1,qMin<qreal>(26*ratio,qMin(width-4*ratio,height-6*ratio)));
    const QRectF feedback((width-circleSide)/2,(height-circleSide)/2,circleSide,circleSide);
    painter.setPen(QPen(QColor(235,235,235,100),qMax<qreal>(.5,ratio*.5)));
    painter.setBrush(QColor(255,255,255,enabled ? 38 : 20));painter.drawEllipse(feedback);
    if(enabled && (hovered>0 || pressed>0)) {
        painter.setPen(Qt::NoPen);
        QColor fill=pressed>0 ? appearance.selection.darker(103) : appearance.selection;
        fill.setAlphaF(qMax(hovered,pressed)*(pressed>0 ? .40 : .26));
        painter.setBrush(fill);
        painter.drawEllipse(feedback);
    }
    const QString file=index==0 ? QStringLiteral("caption-minimize.svg") : index==1 ? (IsZoomed(hwnd) ? QStringLiteral("caption-restore.svg") : QStringLiteral("caption-maximize.svg")) : QStringLiteral("caption-close.svg");
    QByteArray source=readText(index==3 ? QStringLiteral(":/maclight/icons/qstyle-question.svg") : QStringLiteral(":/maclight/controls/")+file).toUtf8();
    const qreal strength=qMax(hovered,pressed);
    const QColor ink=!enabled ? appearance.disabled : QColor(
        qRound(appearance.captionIcon.red()*(1-strength)+appearance.text.red()*strength),
        qRound(appearance.captionIcon.green()*(1-strength)+appearance.text.green()*strength),
        qRound(appearance.captionIcon.blue()*(1-strength)+appearance.text.blue()*strength));
    source.replace("#7F8995",ink.name().toLatin1());
    source.replace("#9098A2",ink.name().toLatin1());
    source.replace("#6E6E73",ink.name().toLatin1());
    source.replace("#8E8E93",ink.name().toLatin1());
    QSvgRenderer renderer(source);
    const qreal side=qMax(qreal(1),qMin(12*ratio,qMin(width-4*ratio,height-4*ratio)));
    renderer.render(&painter,QRectF((width-side)/2,(height-side)/2,side,side));
    const QColor veil=focusHierarchyWindowVeil(QWidget::find(reinterpret_cast<WId>(hwnd)));
    if(veil.isValid() && veil.alpha()>0) painter.fillRect(image.rect(),veil);
    painter.end();
    return image;
}

void paintCaptionButton(HWND hwnd,HDC dc,const RECT &rectangle,int index,int captionTop,int captionBottom) {
    const QImage image=captionButtonImage(hwnd,rectangle,index,captionTop,captionBottom);
    if(image.isNull()) return;
    const int width=image.width(),height=image.height();
    BITMAPINFO bitmap{};
    bitmap.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth=width;
    bitmap.bmiHeader.biHeight=-height;
    bitmap.bmiHeader.biPlanes=1;
    bitmap.bmiHeader.biBitCount=32;
    bitmap.bmiHeader.biCompression=BI_RGB;
    SetDIBitsToDevice(dc,rectangle.left,rectangle.top,width,height,0,0,0,height,image.constBits(),&bitmap,DIB_RGB_COLORS);
}

struct CaptionOverlay {
    HWND window=nullptr;
    QRect bounds;
    QImage image;
};
QHash<quintptr,CaptionOverlay> captionOverlays;

LRESULT CALLBACK captionOverlayProc(HWND hwnd,UINT message,WPARAM wparam,LPARAM lparam) {
    if(message==WM_NCHITTEST) return HTTRANSPARENT;
    if(message==WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if(message==WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd,message,wparam,lparam);
}

void destroyCaptionOverlay(HWND owner) {
    const auto found=captionOverlays.find(reinterpret_cast<quintptr>(owner));
    if(found==captionOverlays.end()) return;
    const HWND overlay=found->window;
    captionOverlays.erase(found);
    RemovePropW(owner,L"TS3MacLightCaptionOverlay");
    if(IsWindow(overlay)) DestroyWindow(overlay);
}

void stopCaptionRendering() {
    captionClosing=true;
    if(captionAnimationTimer) KillTimer(nullptr,captionAnimationTimer);
    captionAnimationTimer=0;
    captionTransitions.clear();
    const auto owners=captionOverlays.keys();
    for(const auto owner:owners) destroyCaptionOverlay(reinterpret_cast<HWND>(owner));
    captionBuffers.clear();
}

void updateCaptionOverlay(HWND owner) {
    if(captionClosing || QCoreApplication::closingDown() || !IsWindow(owner)) return;
    static thread_local bool updating=false;
    if(updating) return;
    QScopedValueRollback<bool> guard(updating,true);
    const quintptr key=reinterpret_cast<quintptr>(owner);
    // 拖动/缩放过程中不显示浮层（见 frameProc 中 WM_ENTERSIZEMOVE）；暂停重画期间保持原状
    if(captionRedrawLocked) return;
    if(GetPropW(owner,L"TS3MacLightSizeMove")) {
        const auto found=captionOverlays.constFind(key);
        if(found!=captionOverlays.cend() && IsWindow(found->window) && IsWindowVisible(found->window)) ShowWindow(found->window,SW_HIDE);
        return;
    }
    // 3.7.13：最小化期间以及从最小化恢复的展开动画期间不建浮层（见 frameProc 中 WM_SIZE）
    if(GetPropW(owner,L"TS3MacLightRestoreHold")) return;
    if(!IsWindowVisible(owner) || IsIconic(owner)) {
        const auto found=captionOverlays.constFind(key);
        if(found!=captionOverlays.cend() && IsWindow(found->window)) ShowWindow(found->window,SW_HIDE);
        return;
    }
    RECT frame{};
    if(!GetWindowRect(owner,&frame)) return;
    const int border=IsZoomed(owner) ? windowMetric(owner,SM_CYFRAME) : windowMetric(owner,SM_CYFRAME)+windowMetric(owner,SM_CXPADDEDBORDER);
    const int bottom=captionHeight(owner);
    RECT nativeButtons[3]{};
    captionButtons(owner,frame,border,bottom,nativeButtons);
    RECT buttons[4]={nativeButtons[0],nativeButtons[1],nativeButtons[2],{}};
    buttons[3]=captionHelpRectangle(owner,frame,border,bottom);
    QRect bounds;
    for(const auto &button:buttons) if(button.right>button.left)
        bounds=bounds.united(QRect(button.left,button.top,button.right-button.left,button.bottom-button.top));
    if(bounds.isEmpty()) { destroyCaptionOverlay(owner); return; }
    // 原生表面高度取实际尺寸，位置始终锚定当前窗口；不合并可能滞后的屏幕坐标。
    TITLEBARINFOEX native{};native.cbSize=sizeof(native);
    SendMessageW(owner,WM_GETTITLEBARINFOEX,0,reinterpret_cast<LPARAM>(&native));
    const int indices[4]={2,3,5,4};
    for(int i=0;i<4;++i) {
        RECT rectangle=native.rgrect[indices[i]];
        if(buttons[i].right<=buttons[i].left || rectangle.right<=rectangle.left || (native.rgstate[indices[i]]&STATE_SYSTEM_INVISIBLE)) continue;
        const int height=qBound(1,int(rectangle.bottom-rectangle.top),qMax(1,int(frame.bottom-frame.top)/2));
        bounds=bounds.united(QRect(buttons[i].left,border,buttons[i].right-buttons[i].left,height));
    }
    // 原生按钮若因主题或 DPI 高于自定义标题带，仍完整遮住其实际矩形，不按标题高度截断。
    bounds=bounds.intersected(QRect(0,0,frame.right-frame.left,frame.bottom-frame.top));
    if(bounds.isEmpty()) return;
    auto &overlay=captionOverlays[key];
    if(!IsWindow(overlay.window)) {
        HMODULE module=nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&captionOverlayProc),&module);
        WNDCLASSEXW windowClass{};windowClass.cbSize=sizeof(windowClass);
        windowClass.hInstance=module;windowClass.lpfnWndProc=captionOverlayProc;
        windowClass.lpszClassName=L"TS3MacLightCaptionSurfaceV12";
        if(!RegisterClassExW(&windowClass) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) { captionOverlays.remove(key);return; }
        // 分离合成表面而不分离输入：系统仍命中原 HWND，原 DefSubclassProc 独占动作和捕获。
        overlay.window=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,
            windowClass.lpszClassName,L"",WS_POPUP,0,0,1,1,owner,nullptr,module,nullptr);
        if(!overlay.window) { captionOverlays.remove(key);return; }
        SetPropW(owner,L"TS3MacLightCaptionOverlay",reinterpret_cast<HANDLE>(overlay.window));
    }
    QImage image(bounds.size(),QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&image);
    const QImage material=frameMaterialRegion(owner,bounds);
    const int span=qMax(1,bottom-border-1);
    if(!material.isNull()) painter.drawImage(QPoint(),material);
    else for(int y=0;y<image.height();++y) {
        const int part=qBound(0,bounds.top()+y-border,span);
        painter.fillRect(0,y,image.width(),1,hierarchyCaptionColor(owner,QColor(
            (appearance.captionTop.red()*(span-part)+appearance.captionBottom.red()*part)/span,
            (appearance.captionTop.green()*(span-part)+appearance.captionBottom.green()*part)/span,
            (appearance.captionTop.blue()*(span-part)+appearance.captionBottom.blue()*part)/span)));
    }
    for(int i=0;i<4;++i) if(buttons[i].right>buttons[i].left)
        painter.drawImage(QPoint(buttons[i].left-bounds.left(),buttons[i].top-bounds.top()),captionButtonImage(owner,buttons[i],i,border,bottom));
    painter.end();
    HDC memory=CreateCompatibleDC(nullptr);
    BITMAPINFO bitmap{};bitmap.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth=image.width();bitmap.bmiHeader.biHeight=-image.height();
    bitmap.bmiHeader.biPlanes=1;bitmap.bmiHeader.biBitCount=32;bitmap.bmiHeader.biCompression=BI_RGB;
    void *pixels=nullptr;
    HBITMAP dib=memory ? CreateDIBSection(memory,&bitmap,DIB_RGB_COLORS,&pixels,nullptr,0) : nullptr;
    if(dib && pixels) {
        std::memcpy(pixels,image.constBits(),size_t(image.bytesPerLine())*image.height());
        HGDIOBJ previous=SelectObject(memory,dib);
        POINT destination{frame.left+bounds.left(),frame.top+bounds.top()},source{};
        SIZE size{image.width(),image.height()};BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        const BOOL updated=UpdateLayeredWindow(overlay.window,nullptr,&destination,&size,memory,&source,0,&blend,ULW_ALPHA);
        SelectObject(memory,previous);
        if(updated) {
            overlay.bounds=bounds;overlay.image=image;
            // 放在 owner 的紧邻上方，不使用 TOPMOST，也不把父窗覆盖层抬到模态子窗之上。
            HWND above=GetWindow(owner,GW_HWNDPREV);
            if(above==overlay.window) SetWindowPos(overlay.window,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW|SWP_NOOWNERZORDER);
            else SetWindowPos(overlay.window,above ? above : HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW|SWP_NOOWNERZORDER);
        }
    }
    if(dib) DeleteObject(dib);
    if(memory) DeleteDC(memory);
}

// 标题栏使用确认稿的逻辑高度；拖动、系统菜单、缩放及系统按钮仍由原窗口过程执行。
void paintCaptionDirect(HWND hwnd,HDC supplied) {
    if(captionClosing || QCoreApplication::closingDown()) return;
    if (!IsWindow(hwnd) || IsIconic(hwnd)) { if(!supplied) updateCaptionOverlay(hwnd);return; }
    RECT windowRect{};
    if (!GetWindowRect(hwnd,&windowRect)) return;
    HDC dc = supplied ? supplied : GetWindowDC(hwnd);
    if (!dc) return;
    const int saved = SaveDC(dc);
    const int width = windowRect.right-windowRect.left;
    const int border = IsZoomed(hwnd) ? windowMetric(hwnd,SM_CYFRAME) : windowMetric(hwnd,SM_CYFRAME)+windowMetric(hwnd,SM_CXPADDEDBORDER);
    const int bottom = captionHeight(hwnd);
    const int side = windowMetric(hwnd,SM_CXFRAME)+windowMetric(hwnd,SM_CXPADDEDBORDER);
    // 覆盖系统旧式彩色边框，仅保留原有缩放命中区域和系统动作。
    const int height=windowRect.bottom-windowRect.top;
    POINT clientOrigin{}; RECT clientBounds{};
    ClientToScreen(hwnd,&clientOrigin); GetClientRect(hwnd,&clientBounds);
    const int leftMargin=clientOrigin.x-windowRect.left;
    const int clientBottom=clientOrigin.y-windowRect.top+clientBounds.bottom;
    HBRUSH frameBrush=CreateSolidBrush(gdiColor(hierarchyCaptionColor(hwnd,appearance.window)));
    const RECT strips[]={{0,0,width,border},{0,0,leftMargin,height},{width-leftMargin,0,width,height},{0,clientBottom,width,height}};
    for(const RECT &strip:strips) if(!paintFrameMaterial(hwnd,dc,strip)) FillRect(dc,&strip,frameBrush);
    DeleteObject(frameBrush);
    RECT caption{side,border,width-side,bottom};
    if (caption.bottom <= caption.top || caption.right <= caption.left) {
        if (saved) RestoreDC(dc,saved);
        if (!supplied) ReleaseDC(hwnd,dc);
        return;
    }
    const RECT captionBackground{qMin(side,leftMargin),border,qMax(width-side,width-leftMargin),bottom};
    const bool materialCaption=paintFrameMaterial(hwnd,dc,captionBackground);
    if(!materialCaption) for (int y=caption.top;y<caption.bottom;++y) {
        const int part=y-caption.top,span=qMax<int>(1,caption.bottom-caption.top-1);
        const QColor color((appearance.captionTop.red()*(span-part)+appearance.captionBottom.red()*part)/span,
                           (appearance.captionTop.green()*(span-part)+appearance.captionBottom.green()*part)/span,
                           (appearance.captionTop.blue()*(span-part)+appearance.captionBottom.blue()*part)/span);
        HBRUSH brush=CreateSolidBrush(gdiColor(hierarchyCaptionColor(hwnd,color)));
        RECT line{caption.left,y,caption.right,y+1};
        FillRect(dc,&line,brush); DeleteObject(brush);
    }
    HBRUSH lineBrush=CreateSolidBrush(gdiColor(hierarchyCaptionColor(hwnd,appearance.border)));
    RECT bottomLine{caption.left,caption.bottom-1,caption.right,caption.bottom};
    if(!materialCaption) FillRect(dc,&bottomLine,lineBrush); DeleteObject(lineBrush);
    RECT buttonRects[3]{};
    captionButtons(hwnd,windowRect,border,bottom,buttonRects);
    const RECT helpRect=captionHelpRectangle(hwnd,windowRect,border,bottom);
    int buttonLeft=width-side;
    for(int i=0;i<3;++i) {
        if(buttonRects[i].right>buttonRects[i].left) buttonLeft=qMin(buttonLeft,static_cast<int>(buttonRects[i].left));
    }
    if(helpRect.right>helpRect.left) buttonLeft=qMin(buttonLeft,static_cast<int>(helpRect.left));
    wchar_t text[512]{};
    GetWindowTextW(hwnd,text,512);
    LOGFONTW font{};
    font.lfHeight=-uiPixels(hwnd,13);
    font.lfWeight=FW_LIGHT;
    font.lfQuality=CLEARTYPE_QUALITY;
    lstrcpynW(font.lfFaceName,reinterpret_cast<const wchar_t *>(appearance.captionFamily.utf16()),LF_FACESIZE);
    HFONT handle=CreateFontIndirectW(&font);
    HGDIOBJ previousFont=SelectObject(dc,handle);
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,gdiColor(hierarchyCaptionColor(hwnd,appearance.text)));
    RECT textRect=caption;
    const int symmetricMargin=qMax(buttonLeft<width ? width-buttonLeft : 50,40);
    textRect.left=qMax<int>(textRect.left,symmetricMargin);
    textRect.right=qMin<int>(textRect.right,width-symmetricMargin);
    DrawTextW(dc,text,-1,&textRect,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
    SelectObject(dc,previousFont); DeleteObject(handle);
    for(int i=0;i<3;++i) {
        paintCaptionButton(hwnd,dc,buttonRects[i],i,border,bottom);
    }
    // 保留原生帮助按钮的可见性及 HTHELP 命中，避免子窗出现不可见的旧功能热点。
    paintCaptionButton(hwnd,dc,helpRect,3,border,bottom);
    HBRUSH finishLine=CreateSolidBrush(gdiColor(hierarchyCaptionColor(hwnd,appearance.border)));
    if(!materialCaption) FillRect(dc,&bottomLine,finishLine); DeleteObject(finishLine);
    HPEN framePen=CreatePen(PS_SOLID,qMax(1,uiPixels(hwnd,1)),gdiColor(hierarchyCaptionColor(hwnd,appearance.border)));
    HGDIOBJ oldFramePen=SelectObject(dc,framePen),oldFrameBrush=SelectObject(dc,GetStockObject(NULL_BRUSH));
    if(!materialCaption) Rectangle(dc,0,0,width,height);
    SelectObject(dc,oldFrameBrush); SelectObject(dc,oldFramePen); DeleteObject(framePen);
    if (saved) RestoreDC(dc,saved);
    if (!supplied) ReleaseDC(hwnd,dc);
    if (!supplied) updateCaptionOverlay(hwnd);
}

void paintCaption(HWND hwnd,HDC supplied=nullptr) {
    if(supplied) { paintCaptionDirect(hwnd,supplied);return; }
    if(captionClosing || captionRedrawLocked || QCoreApplication::closingDown()) return;
    if(!IsWindow(hwnd) || IsIconic(hwnd)) { updateCaptionOverlay(hwnd);return; }
    RECT native{},client{};POINT origin{};
    if(!GetWindowRect(hwnd,&native) || !GetClientRect(hwnd,&client) || !ClientToScreen(hwnd,&origin)) return;
    const int width=native.right-native.left,height=native.bottom-native.top;
    const auto buffer=captionBuffer(hwnd);
    if(!buffer->ensure(width,height)) { paintCaptionDirect(hwnd,nullptr);return; }
    const int left=origin.x-native.left,top=origin.y-native.top;
    const int right=left+client.right,bottom=top+client.bottom;
    const RECT nonClient[]={{0,0,width,top},{0,top,left,bottom},{right,top,width,bottom},{0,bottom,width,height}};
    HBRUSH base=CreateSolidBrush(gdiColor(hierarchyCaptionColor(hwnd,appearance.window)));
    // 包含系统边距与标题内边距之间的窄带，缓冲区不会留下未写入的黑色像素。
    for(const RECT &area:nonClient) if(area.right>area.left && area.bottom>area.top)
        if(!paintFrameMaterial(hwnd,buffer->dc,area)) FillRect(buffer->dc,&area,base);
    DeleteObject(base);
    paintCaptionDirect(hwnd,buffer->dc);
    HDC target=GetWindowDC(hwnd);if(!target) return;
    const int saved=SaveDC(target);
    const int clipped=saved ? ExcludeClipRect(target,origin.x-native.left,origin.y-native.top,
        origin.x-native.left+client.right,origin.y-native.top+client.bottom) : ERROR;
    if(clipped==ERROR) {
        if(saved) RestoreDC(target,saved);ReleaseDC(hwnd,target);
        paintCaptionDirect(hwnd,nullptr);return;
    }
    // 非客户区背景、标题和按钮在同一内存帧完成，只提交一次，不闪露中间清底。
    BitBlt(target,0,0,width,height,buffer->dc,0,0,SRCCOPY);
    if(saved) RestoreDC(target,saved);ReleaseDC(hwnd,target);
    updateCaptionOverlay(hwnd);
}

// 仅将本程序自己的绘制合成到离屏内存，供关闭尾段使用，不读取桌面。
QImage windowVisualFrame(QWidget *widget,QRect *nativeBounds) {
    if(!widget || !widget->internalWinId()) return {};
    const HWND hwnd=reinterpret_cast<HWND>(widget->internalWinId());RECT bounds{};POINT client{};
    if(!GetWindowRect(hwnd,&bounds) || !ClientToScreen(hwnd,&client)) return {};
    const int width=bounds.right-bounds.left,height=bounds.bottom-bounds.top;
    if(width<=0 || height<=0 || width>8192 || height>8192 || qint64(width)*height>16*1024*1024) return {};
    HDC memory=CreateCompatibleDC(nullptr);if(!memory) return {};
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=width;
    info.bmiHeader.biHeight=-height;info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
    void *pixels=nullptr;HBITMAP bitmap=CreateDIBSection(memory,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    if(!bitmap || !pixels) { if(bitmap) DeleteObject(bitmap);DeleteDC(memory);return {}; }
    HGDIOBJ previous=SelectObject(memory,bitmap);
    if(!previous || previous==HGDI_ERROR) { DeleteObject(bitmap);DeleteDC(memory);return {}; }
    auto *words=static_cast<quint32 *>(pixels);std::fill(words,words+size_t(width)*height,quint32(0xfff7f8fa));
    paintCaption(hwnd,memory);
    QImage result(static_cast<const uchar *>(pixels),width,height,width*4,QImage::Format_RGB32);result=result.copy();
    SelectObject(memory,previous);DeleteObject(bitmap);DeleteDC(memory);
    result=result.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    {
        QPainter painter(&result);painter.translate(client.x-bounds.left,client.y-bounds.top);
        const qreal dpr=widget->devicePixelRatioF();painter.scale(dpr,dpr);
        widget->render(&painter,QPoint(),QRegion(),QWidget::DrawWindowBackground|QWidget::DrawChildren);
    }
    if(nativeBounds) *nativeBounds=QRect(bounds.left,bounds.top,width,height);
    result.setDevicePixelRatio(widget->devicePixelRatioF());return result;
}

class ChatBubbleLayer final : public QObject {
public:
    explicit ChatBubbleLayer(QTextEdit *editor) : QObject(editor),edit(editor) {
        editor->viewport()->setProperty("maclightFrostedBrushOnly",true);
        attachFrostedSurface(editor->viewport(),FrostedRole::Panel,editor->window());
        editor->viewport()->installEventFilter(this);
    }
protected:
    bool eventFilter(QObject *object,QEvent *event) override {
        if(!edit || object!=edit->viewport() || event->type()!=QEvent::Paint) return false;
        QWidget *viewport=edit->viewport();QPainter painter(viewport);if(!painter.isActive()) return false;
        painter.setRenderHint(QPainter::Antialiasing);
        const QPointF offset(-edit->horizontalScrollBar()->value(),-edit->verticalScrollBar()->value());
        QTextBlock block=edit->cursorForPosition(QPoint(0,0)).block();
        for(int count=0;block.isValid() && count<180;block=block.next(),++count) {
            if(block.text().trimmed().isEmpty()) continue;
            QRectF box=edit->document()->documentLayout()->blockBoundingRect(block).translated(offset);
            if(box.top()>viewport->height()) break;if(box.bottom()<0) continue;
            const qreal textWidth=block.layout() ? block.layout()->maximumWidth() : box.width();
            box.setWidth(qMin<qreal>(viewport->width()-12,qMax<qreal>(48,textWidth+16)));
            box.adjust(-4,1,4,-1);box=box.intersected(QRectF(viewport->rect()).adjusted(4,0,-4,0));
            QPainterPath path;path.addRoundedRect(box,12,12);painter.save();painter.setClipPath(path,Qt::IntersectClip);
            if(!paintFrostedMaterial(painter,viewport,box)) painter.fillRect(box,QColor(250,251,252,160));
            painter.restore();painter.setPen(QPen(QColor(255,255,255,56),.7));painter.setBrush(Qt::NoBrush);painter.drawPath(path);
        }
        return false;
    }
private:
    QPointer<QTextEdit> edit;
};

void renderClient(HWND hwnd,HDC dc,bool clientOrigin) {
    // 只渲染本进程原有 Qt 控件，不读取显示器或其他进程的像素。
    static thread_local bool rendering=false;
    if(rendering || !qApp || QThread::currentThread()!=qApp->thread() || !dc) return;
    QWidget *widget=QWidget::find(reinterpret_cast<WId>(hwnd));
    if(!widget || !widget->isVisible()) return;
    rendering=true;
    const QImage image=widget->grab().toImage().convertToFormat(QImage::Format_ARGB32);
    rendering=false;
    if(image.isNull()) return;
    RECT client{},window{};
    GetClientRect(hwnd,&client); GetWindowRect(hwnd,&window);
    POINT origin{};
    ClientToScreen(hwnd,&origin);
    const int x=clientOrigin ? 0 : origin.x-window.left;
    const int y=clientOrigin ? 0 : origin.y-window.top;
    BITMAPINFO bitmap{};
    bitmap.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth=image.width();
    bitmap.bmiHeader.biHeight=-image.height();
    bitmap.bmiHeader.biPlanes=1;
    bitmap.bmiHeader.biBitCount=32;
    bitmap.bmiHeader.biCompression=BI_RGB;
    // 打印验证只按目标像素一比一输出，不让打印路径二次拉伸文字。
    if(image.width()==client.right-client.left && image.height()==client.bottom-client.top)
        SetDIBitsToDevice(dc,x,y,image.width(),image.height(),0,0,0,image.height(),image.constBits(),&bitmap,DIB_RGB_COLORS);
}

LRESULT CALLBACK frameProc(HWND hwnd,UINT message,WPARAM wparam,LPARAM lparam,UINT_PTR,DWORD_PTR) {
    if(message==WM_NCDESTROY) {
        captionBuffers.remove(reinterpret_cast<quintptr>(hwnd));
        destroyCaptionOverlay(hwnd);
        removeCaptionTransition(hwnd);
        RemovePropW(hwnd,L"TS3MacLightHotButton"); RemovePropW(hwnd,L"TS3MacLightPressedButton"); RemovePropW(hwnd,L"TS3MacLightDownButton");
        RemovePropW(hwnd,L"TS3MacLightRestoreHold"); RemovePropW(hwnd,L"TS3MacLightSizeMove");
        RemoveWindowSubclass(hwnd,frameProc,FrameSubclassId);
        return DefSubclassProc(hwnd,message,wparam,lparam);
    }
    if(captionClosing) return DefSubclassProc(hwnd,message,wparam,lparam);
    if(message==WM_SHOWWINDOW && !wparam) {
        const auto overlay=captionOverlays.constFind(reinterpret_cast<quintptr>(hwnd));
        if(overlay!=captionOverlays.cend()) ShowWindow(overlay->window,SW_HIDE);
    }
    // 系统主题还会单独补画标题与边框；已有自绘框架时直接完成同一套 SVG 标题绘制。
    if(message==0x00AE || message==0x00AF) { paintCaption(hwnd); return 0; }
    // 深色主题下若先让系统画默认标题栏/边框再覆盖，拖动和切换激活时会闪白：自绘已覆盖整个非客户区，直接完成绘制
    if(message==WM_NCPAINT) { paintCaption(hwnd); return 0; }
    if(message==WM_NCACTIVATE) {
        // lParam 为 -1 时系统只更新激活状态、不重画非客户区
        const LRESULT activated=DefSubclassProc(hwnd,message,wparam,-1);
        paintCaption(hwnd);
        return activated;
    }
    if((message==WM_ENABLE && !wparam) || (message==WM_SHOWWINDOW && !wparam)
        || (message==WM_ACTIVATE && LOWORD(wparam)==WA_INACTIVE)) {
        RemovePropW(hwnd,L"TS3MacLightHotButton");RemovePropW(hwnd,L"TS3MacLightPressedButton");
        removeCaptionTransition(hwnd);
    }
    if(message==WM_NCMOUSEMOVE || message==WM_NCMOUSEHOVER || message==WM_NCLBUTTONDOWN) {
        const int hot=captionButtonAt(hwnd,lparam);
        SetPropW(hwnd,L"TS3MacLightHotButton",reinterpret_cast<HANDLE>(static_cast<quintptr>(hot+1)));
        beginCaptionTransition(hwnd);
        TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT),TME_LEAVE|TME_NONCLIENT,hwnd,0};
        TrackMouseEvent(&tracking);
        if(message==WM_NCLBUTTONDOWN && hot>=0) {
            SetPropW(hwnd,L"TS3MacLightPressedButton",reinterpret_cast<HANDLE>(static_cast<quintptr>(hot+1)));
            beginCaptionTransition(hwnd,hot);
            paintCaption(hwnd);
            // 在进入原系统同步跟踪前独立提交合成表面，不依赖 owner 的非客户区 DC 绘制成功。
            updateCaptionOverlay(hwnd);
        }
    } else if(message==WM_NCMOUSELEAVE || message==WM_MOUSEMOVE) {
        const bool changed=GetPropW(hwnd,L"TS3MacLightHotButton")!=nullptr || GetPropW(hwnd,L"TS3MacLightPressedButton")!=nullptr;
        RemovePropW(hwnd,L"TS3MacLightHotButton");
        RemovePropW(hwnd,L"TS3MacLightPressedButton");   // 在按钮外松开鼠标时清除按下态
        if(changed) beginCaptionTransition(hwnd);
        if(message==WM_MOUSEMOVE && changed) paintCaption(hwnd);
    }
    // 标题栏按钮的按下/松开完全自行处理，不再交给系统的同步按钮跟踪循环：
    // 系统跟踪按自身主题按钮位置判定，和自绘按钮不一致时会出现“点击无效”或窗口卡在跟踪状态（像卡死）。
    // 在同一按钮上按下并松开后，发出与标准窗口相同的系统命令，关闭确认、最小化到托盘等原逻辑不变。
    // 在按钮以外的位置按下鼠标，作废之前记录的按钮按下
    if(((message==WM_NCLBUTTONDOWN || message==WM_NCLBUTTONDBLCLK) && wparam!=HTMINBUTTON && wparam!=HTMAXBUTTON && wparam!=HTCLOSE)
        || message==WM_LBUTTONDOWN || message==WM_NCRBUTTONDOWN || message==WM_RBUTTONDOWN) RemovePropW(hwnd,L"TS3MacLightDownButton");
    if((message==WM_NCLBUTTONDOWN || message==WM_NCLBUTTONDBLCLK) && (wparam==HTMINBUTTON || wparam==HTMAXBUTTON || wparam==HTCLOSE)) {
        const int hot=captionButtonAt(hwnd,lparam);
        if(hot>=0 && hot<3) {
            SetPropW(hwnd,L"TS3MacLightHotButton",reinterpret_cast<HANDLE>(static_cast<quintptr>(hot+1)));
            SetPropW(hwnd,L"TS3MacLightPressedButton",reinterpret_cast<HANDLE>(static_cast<quintptr>(hot+1)));
            // 单独记录“按下的是哪个按钮”：激活窗口时系统可能补发“鼠标离开”，会清掉显示用的按下态，但不能影响松开时的判定
            SetPropW(hwnd,L"TS3MacLightDownButton",reinterpret_cast<HANDLE>(static_cast<quintptr>(hot+1)));
            beginCaptionTransition(hwnd,hot);
            paintCaption(hwnd);
            return 0;
        }
    }
    if(message==WM_NCLBUTTONUP && (wparam==HTMINBUTTON || wparam==HTMAXBUTTON || wparam==HTCLOSE)) {
        const int pressedButton=int(reinterpret_cast<quintptr>(GetPropW(hwnd,L"TS3MacLightDownButton")))-1;
        const int hot=captionButtonAt(hwnd,lparam);
        RemovePropW(hwnd,L"TS3MacLightPressedButton");RemovePropW(hwnd,L"TS3MacLightDownButton");
        beginCaptionTransition(hwnd);
        paintCaption(hwnd);
        if(pressedButton>=0 && pressedButton==hot) {
            UINT command=hot==0 ? SC_MINIMIZE : hot==1 ? (IsZoomed(hwnd) ? SC_RESTORE : SC_MAXIMIZE) : SC_CLOSE;
            bool allowed=true;
            if(command==SC_CLOSE) {
                HMENU menu=GetSystemMenu(hwnd,FALSE);
                const UINT state=menu ? GetMenuState(menu,SC_CLOSE,MF_BYCOMMAND) : UINT(-1);
                allowed=state==UINT(-1) || !(state&(MF_DISABLED|MF_GRAYED));
            }
            if(allowed) PostMessageW(hwnd,WM_SYSCOMMAND,command,lparam);
        }
        return 0;
    }
    quint64 transitionToken=0;
    // 3.7.11：拖动/缩放窗口期间隐藏按钮浮层。浮层是独立窗口，只能在收到移动消息后才跟上，
    // 每一帧都会落后主窗口一点（Win11 上表现为标题栏按钮拖动时闪烁）；标题栏本身已画好相同按钮，随窗口一起移动。
    if(message==WM_ENTERSIZEMOVE) {
        SetPropW(hwnd,L"TS3MacLightSizeMove",reinterpret_cast<HANDLE>(1));
        const auto overlay=captionOverlays.constFind(reinterpret_cast<quintptr>(hwnd));
        if(overlay!=captionOverlays.cend() && IsWindow(overlay->window)) ShowWindow(overlay->window,SW_HIDE);
    } else if(message==WM_EXITSIZEMOVE) {
        RemovePropW(hwnd,L"TS3MacLightSizeMove");
        const LRESULT done=DefSubclassProc(hwnd,message,wparam,lparam);
        paintCaption(hwnd);
        return done;
    }
    // 3.7.11：系统处理更换图标/标题时会先自行画一遍原生标题栏，再由自绘覆盖，造成闪烁（状态角标随离开状态更换图标时明显）。
    // 处理期间暂时去掉 WS_VISIBLE 标记（窗口仍在屏幕上，只是系统不重画），处理完再自绘一次。
    if((message==WM_SETICON || message==WM_SETTEXT) && (GetWindowLongPtrW(hwnd,GWL_STYLE)&WS_VISIBLE)) {
        const LONG_PTR style=GetWindowLongPtrW(hwnd,GWL_STYLE);
        captionRedrawLocked=true;
        SetWindowLongPtrW(hwnd,GWL_STYLE,style&~WS_VISIBLE);
        const LRESULT done=DefSubclassProc(hwnd,message,wparam,lparam);
        SetWindowLongPtrW(hwnd,GWL_STYLE,style);
        captionRedrawLocked=false;
        paintCaption(hwnd);
        return done;
    }
    if(captionRedrawLocked && (message==WM_STYLECHANGING || message==WM_STYLECHANGED)) return DefSubclassProc(hwnd,message,wparam,lparam);
    // 3.7.13：按钮浮层是主窗口拥有的独立窗口。最小化时若交给系统自动隐藏，恢复时系统会立即把它显示出来，
    // 而主窗口还在播放 Win11 展开动画，于是屏幕上先冒出一组悬空的按钮（从最小化恢复/最大化时明显）。
    // 因此最小化前就销毁浮层，恢复后等展开动画结束再重建；其间标题栏按钮由主窗口自绘，外观不变。
    if((message==WM_SYSCOMMAND && UINT(wparam&0xfff0)==SC_MINIMIZE) || (message==WM_SIZE && wparam==SIZE_MINIMIZED)) {
        SetPropW(hwnd,L"TS3MacLightRestoreHold",reinterpret_cast<HANDLE>(1));
        destroyCaptionOverlay(hwnd);
    } else if(message==WM_WINDOWPOSCHANGED && GetPropW(hwnd,L"TS3MacLightRestoreHold") && !IsIconic(hwnd) && IsWindowVisible(hwnd)) {
        // 恢复（含从托盘重新显示）：等展开动画结束再重建浮层；连续多次变化只以最后一次为准
        static quint64 restoreSerial=0;
        const quint64 serial=++restoreSerial;
        QTimer::singleShot(350,qApp,[hwnd,serial] {
            if(serial!=restoreSerial || !IsWindow(hwnd) || IsIconic(hwnd)) return;
            RemovePropW(hwnd,L"TS3MacLightRestoreHold");
            updateCaptionOverlay(hwnd);
        });
    }
    if(message==WM_SYSCOMMAND) {
        const UINT command=UINT(wparam&0xfff0);
        if(command==SC_MINIMIZE || command==SC_MAXIMIZE || command==SC_RESTORE || command==SC_CLOSE) {
            QWidget *window=QWidget::find(reinterpret_cast<WId>(hwnd));
            if(window && window->inherits("MainWindow")) transitionToken=prepareFrostedWindowTransition(window,command);
        }
    }
    // 原系统命令立即转交原窗口过程；辅助视觉层不改变几何、状态或关闭时序。
    const LRESULT result=DefSubclassProc(hwnd,message,wparam,lparam);
    if(transitionToken) completeFrostedWindowTransition(transitionToken);
    if(message==WM_NCLBUTTONDOWN || message==WM_NCLBUTTONUP || message==WM_CANCELMODE || message==WM_CAPTURECHANGED) {
        RemovePropW(hwnd,L"TS3MacLightPressedButton");
        if(IsWindow(hwnd)) {
            // 跟踪返回时同步当前可得位置；查询失败时保留上一次已知热态。
            refreshCaptionHotFromCursor(hwnd);
            beginCaptionTransition(hwnd);
        }
        if(IsWindow(hwnd)) paintCaption(hwnd);
    }
    if(message==WM_NCHITTEST && (result==HTCLIENT || result==HTCAPTION || result==HTMINBUTTON || result==HTMAXBUTTON || result==HTCLOSE)) {
        RECT frame{}; GetWindowRect(hwnd,&frame);
        POINT point{static_cast<short>(LOWORD(lparam))-frame.left,static_cast<short>(HIWORD(lparam))-frame.top};
        const int border=IsZoomed(hwnd) ? windowMetric(hwnd,SM_CYFRAME) : windowMetric(hwnd,SM_CYFRAME)+windowMetric(hwnd,SM_CXPADDEDBORDER);
        if(point.y>=border && point.y<captionHeight(hwnd)) {
            RECT buttons[3]{}; captionButtons(hwnd,frame,border,captionHeight(hwnd),buttons);
            const LRESULT hits[3]={HTMINBUTTON,HTMAXBUTTON,HTCLOSE};
            for(int i=0;i<3;++i) if(PtInRect(&buttons[i],point)) return hits[i];
            const RECT help=captionHelpRectangle(hwnd,frame,border,captionHeight(hwnd));
            if(PtInRect(&help,point)) return HTHELP;
            const int side=windowMetric(hwnd,SM_CXFRAME)+windowMetric(hwnd,SM_CXPADDEDBORDER);
            if(point.x>=side && point.x<frame.right-frame.left-side) return HTCAPTION;
        }
    }
    switch(message) {
    case WM_NCPAINT: case WM_NCACTIVATE: case WM_ACTIVATE: case WM_SETTEXT: case WM_NCMOUSEMOVE: case WM_NCMOUSEHOVER:
    case WM_NCMOUSELEAVE: case WM_THEMECHANGED: case WM_DWMCOMPOSITIONCHANGED: case WM_STYLECHANGED: case WM_ENABLE:
    case WM_MOVE: case WM_WINDOWPOSCHANGED: case WM_SHOWWINDOW: case WM_DISPLAYCHANGE:
        paintCaption(hwnd); break;
    case WM_SIZE: case WM_DPICHANGED:
        RemovePropW(hwnd,L"TS3MacLightHotButton");RemovePropW(hwnd,L"TS3MacLightPressedButton");
        removeCaptionTransition(hwnd);
        updateRoundedFrame(hwnd); paintCaption(hwnd); break;
    case WM_PRINT:
        if(lparam & PRF_CLIENT) renderClient(hwnd,reinterpret_cast<HDC>(wparam),false);
        if(lparam & PRF_NONCLIENT) paintCaption(hwnd,reinterpret_cast<HDC>(wparam));
        break;
    case WM_PRINTCLIENT:
        renderClient(hwnd,reinterpret_cast<HDC>(wparam),true);
        break;
    default: break;
    }
    return result;
}

class UiController;
UiController *controller=nullptr;
QPixmap statePixmap(QIcon::Mode mode,const QPixmap &source);
QIcon standardIconFor(QStyle::StandardPixmap pixmap);

// 矢量图直接绘入最终目标设备，禁止从固定小尺寸位图放大。
class VectorIconEngine final : public QIconEngine {
public:
    VectorIconEngine(QString prefix,QString file,bool semantic,int limit=0) : base(std::move(prefix)),name(std::move(file)),preserveColor(semantic),logicalLimit(limit) {}
    QIconEngine *clone() const override { return new VectorIconEngine(base,name,preserveColor,logicalLimit); }
    QString key() const override { return QStringLiteral("MacLightVector"); }
    QSize actualSize(const QSize &size,QIcon::Mode,QIcon::State) override {
        // 应用图标参与原生导航的尺寸测量，维持原来的二十四逻辑像素布局。
        // 实际像素绘制仍按调用方目标与 DPR 生成，不限制高清输出尺寸。
        if(logicalLimit<=0) return size;
        const int side=qMin(logicalLimit,qMin(size.width(),size.height()));
        return QSize(side,side);
    }
    void paint(QPainter *painter,const QRect &rect,QIcon::Mode mode,QIcon::State state) override {
        if(!painter || rect.isEmpty()) return;
        QSvgRenderer *svg=renderer(mode,state);
        if(!svg || !svg->isValid()) return;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing,true);
        svg->render(painter,QRectF(rect));
        painter->restore();
    }
    QPixmap pixmap(const QSize &size,QIcon::Mode mode,QIcon::State state) override { return drawPixmap(size,mode,state,1); }
    void virtual_hook(int id,void *data) override {
        if(id==QIconEngine::ScaledPixmapHook) {
            auto *argument=static_cast<QIconEngine::ScaledPixmapArgument *>(data);
            // Qt 五点十五传入的 size 已经乘过设备倍率，不能再乘一次。
            argument->pixmap=drawPixmap(argument->size,argument->mode,argument->state,1);
        } else if(id==QIconEngine::IsNullHook) *static_cast<bool *>(data)=!QFile::exists(base+name);
        else QIconEngine::virtual_hook(id,data);
    }
private:
    QString base,name;
    bool preserveColor;
    int logicalLimit;
    QHash<QString,QSharedPointer<QSvgRenderer>> renderers;
    quint64 revision=0;
    QSvgRenderer *renderer(QIcon::Mode mode,QIcon::State state) {
        const QString folder=preserveColor ? QString() : mode==QIcon::Disabled ? QStringLiteral("disabled/") : state==QIcon::On || mode==QIcon::Selected ? QStringLiteral("selected/") : mode==QIcon::Active ? QStringLiteral("hover/") : QString();
        const QString path=base+folder+name;
        // 主题或强调色变化后丢弃旧渲染器，按新色板重新换色
        if(revision!=themeRevision()) { renderers.clear(); revision=themeRevision(); }
        auto found=renderers.find(path);
        if(found==renderers.end()) {
            QFile file(path);
            const QByteArray bytes=file.open(QIODevice::ReadOnly) ? recolorThemeSvg(file.readAll(),folder) : QByteArray();
            auto svg=QSharedPointer<QSvgRenderer>::create(bytes);
            svg->setAspectRatioMode(Qt::KeepAspectRatio);
            found=renderers.insert(path,svg);
        }
        return found.value().data();
    }
    QPixmap drawPixmap(const QSize &logical,QIcon::Mode mode,QIcon::State state,qreal ratio) {
        if(logical.isEmpty()) return QPixmap();
        ratio=qMax(qreal(1),ratio);
        QPixmap output(QSize(qMax(1,qRound(logical.width()*ratio)),qMax(1,qRound(logical.height()*ratio))));
        output.setDevicePixelRatio(ratio);
        output.fill(Qt::transparent);
        QPainter painter(&output);
        paint(&painter,QRect(QPoint(),logical),mode,state);
        return output;
    }
};

// 仅处理原设置导航及输入模式下拉框的中文绘制，模型数据、行高和交互仍由原客户端持有。
class TextDisplayDelegate final : public QStyledItemDelegate {
public:
    TextDisplayDelegate(QAbstractItemView *view,QAbstractItemDelegate *original,bool navigation) : QStyledItemDelegate(view),previous(original),isNavigation(navigation) {
        setProperty("maclightTextDisplayDelegate",true);
        if(original) {
            connect(original,&QAbstractItemDelegate::commitData,this,&QAbstractItemDelegate::commitData);
            connect(original,&QAbstractItemDelegate::closeEditor,this,&QAbstractItemDelegate::closeEditor);
            connect(original,&QAbstractItemDelegate::sizeHintChanged,this,&QAbstractItemDelegate::sizeHintChanged);
        }
    }
    void paint(QPainter *painter,const QStyleOptionViewItem &option,const QModelIndex &index) const override {
        const QString source=index.data(Qt::DisplayRole).toString();
        QString translated=source;
        if(isNavigation) {
            if(index.row()==1 && source==QStringLiteral("myTeamSpeak")) translated=QStringLiteral("我的账号");
        } else {
            if(source==QStringLiteral("Automatic")) translated=QStringLiteral("自动");
            else if(source==QStringLiteral("Volume Gate")) translated=QStringLiteral("音量门限");
            else if(source==QStringLiteral("Hybrid")) translated=QStringLiteral("混合");
        }
        if(translated==source) {
            if(previous) previous->paint(painter,option,index); else QStyledItemDelegate::paint(painter,option,index);
            return;
        }
        QStyleOptionViewItem rendered=option;
        initStyleOption(&rendered,index);
        rendered.text=translated;
        (option.widget ? option.widget->style() : qApp->style())->drawControl(QStyle::CE_ItemViewItem,&rendered,painter,option.widget);
    }
    QSize sizeHint(const QStyleOptionViewItem &option,const QModelIndex &index) const override { return previous ? previous->sizeHint(option,index) : QStyledItemDelegate::sizeHint(option,index); }
    QWidget *createEditor(QWidget *parent,const QStyleOptionViewItem &option,const QModelIndex &index) const override { return previous ? previous->createEditor(parent,option,index) : QStyledItemDelegate::createEditor(parent,option,index); }
    void setEditorData(QWidget *editor,const QModelIndex &index) const override { if(previous) previous->setEditorData(editor,index); else QStyledItemDelegate::setEditorData(editor,index); }
    void setModelData(QWidget *editor,QAbstractItemModel *model,const QModelIndex &index) const override { if(previous) previous->setModelData(editor,model,index); else QStyledItemDelegate::setModelData(editor,model,index); }
    void updateEditorGeometry(QWidget *editor,const QStyleOptionViewItem &option,const QModelIndex &index) const override { if(previous) previous->updateEditorGeometry(editor,option,index); else QStyledItemDelegate::updateEditorGeometry(editor,option,index); }
    void destroyEditor(QWidget *editor,const QModelIndex &index) const override { if(previous) previous->destroyEditor(editor,index); else QStyledItemDelegate::destroyEditor(editor,index); }
    bool editorEvent(QEvent *event,QAbstractItemModel *model,const QStyleOptionViewItem &option,const QModelIndex &index) override { return previous ? previous->editorEvent(event,model,option,index) : QStyledItemDelegate::editorEvent(event,model,option,index); }
    bool helpEvent(QHelpEvent *event,QAbstractItemView *view,const QStyleOptionViewItem &option,const QModelIndex &index) override { return previous ? previous->helpEvent(event,view,option,index) : QStyledItemDelegate::helpEvent(event,view,option,index); }
private:
    QPointer<QAbstractItemDelegate> previous;
    bool isNavigation;
};

bool toolbarMenuButton(const QWidget *widget) {
    const auto *button=qobject_cast<const QToolButton *>(widget);
    if(!button || button->objectName()==QStringLiteral("qt_toolbar_ext_button")) return false;
    const QAction *action=button->defaultAction();
    if(!button->menu() && !(action && action->menu())
        && button->actions().size()<=(action ? 1 : 0)) return false;
    for(const QWidget *parent=button->parentWidget();parent;parent=parent->parentWidget())
        if(qobject_cast<const QToolBar *>(parent)) return true;
    return false;
}

// 下拉区由同一组 QSS 内边距和子控件尺寸同时参与测量、绘制及原生命中。
// 不注册新动作，不改原 popupMode；只让主图与原菜单箭头拥有各自空间。
void prepareToolbarMenuButton(QToolButton *button) {
    const bool menu=toolbarMenuButton(button);
    const bool left=menu && button->layoutDirection()==Qt::RightToLeft;
    if(button->property("maclightToolbarMenu").toBool()==menu
        && button->property("maclightToolbarMenuLeft").toBool()==left) return;
    button->setProperty("maclightToolbarMenu",menu);
    button->setProperty("maclightToolbarMenuLeft",left);
    button->style()->unpolish(button);
    button->style()->polish(button);
    button->updateGeometry();button->update();
}

// 浅选框位于原按钮后方；下拉按钮按原工具栏布局自然增宽，不压缩主图或相邻按钮。
class ToolbarCardLayer final : public QWidget {
public:
    explicit ToolbarCardLayer(QToolBar *parent) : QWidget(parent),toolbar(parent) {
        setObjectName(QStringLiteral("MacLightToolbarCards"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_TranslucentBackground);
        setFocusPolicy(Qt::NoFocus);
        setStyleSheet(QStringLiteral("background: transparent; border: none;"));
        parent->installEventFilter(this);
        synchronize();
    }
    static QRectF cardRectangle(const QToolButton *button,const QToolBar *bar) {
        const QPoint origin=button->mapTo(const_cast<QToolBar *>(bar),QPoint());
        return QRectF(origin,button->size()).adjusted(-1.5,-2.0,1.5,2.0);
    }
protected:
    bool eventFilter(QObject *watched,QEvent *event) override {
        switch(event->type()) {
        case QEvent::Resize: case QEvent::Show: case QEvent::Hide: case QEvent::Move:
        case QEvent::ChildAdded: case QEvent::ActionAdded: case QEvent::ActionRemoved: case QEvent::LayoutRequest:
        case QEvent::StyleChange: case QEvent::ScreenChangeInternal: case QEvent::LayoutDirectionChange:
            if(!queued) {
                queued=true;
                QTimer::singleShot(0,this,[this] { queued=false;synchronize(); });
            }
            update();break;
        case QEvent::Enter: case QEvent::Leave: case QEvent::MouseMove:
        case QEvent::MouseButtonPress: case QEvent::MouseButtonRelease:
        case QEvent::EnabledChange:
            if(watched!=toolbar) update();break;
        case QEvent::ActionChanged:
            if(!queued) { queued=true;QTimer::singleShot(0,this,[this] { queued=false;synchronize(); }); }
            update();break;
        default:break;
        }
        return false;
    }
    void paintEvent(QPaintEvent *) override {
        if(!toolbar) return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setClipRect(rect().adjusted(0,1,0,-1));
        for(QToolButton *button:toolbar->findChildren<QToolButton *>()) {
            if(!belongs(button) || !button->isVisibleTo(toolbar)) continue;
            const bool enabled=button->isEnabled();
            const bool active=enabled && (button->isDown() || button->isChecked());
            const bool hot=enabled && button->underMouse();
            // B 方案为平面卡片：空闲透明，悬停与按下使用主题色；无描边
            const ThemeColors &theme=themeColors();
            QColor wanted=!enabled ? QColor(Qt::transparent) : active ? (button->isChecked() ? theme.warnBg : theme.selection) : hot ? theme.hover : QColor(Qt::transparent);
            if(!wanted.isValid() || wanted.alpha()==0) wanted=QColor(theme.hover.red(),theme.hover.green(),theme.hover.blue(),0);
            const QColor fill=transitionColor(button,wanted);
            painter.setPen(Qt::NoPen);painter.setBrush(fill);
            painter.drawRoundedRect(cardRectangle(button,toolbar).adjusted(1.5,2.5,-1.5,-2.5),6,6);
        }
    }
private:
    QPointer<QToolBar> toolbar;
    QSet<QToolButton *> observed;
    struct CardTransition { QColor from,current,target;QElapsedTimer clock; };
    QHash<QToolButton *,CardTransition> transitions;
    bool queued=false,animationQueued=false;
    QColor transitionColor(QToolButton *button,const QColor &wanted) {
        auto &value=transitions[button];
        if(!value.target.isValid()) { value.from=value.current=value.target=wanted;return wanted; }
        if(value.target!=wanted) { value.from=value.current;value.target=wanted;value.clock.restart(); }
        if(!value.clock.isValid()) return value.current;
        const qreal progress=qBound<qreal>(0,value.clock.elapsed()/100.0,1);
        const qreal eased=frostedMotionEasedProgress(progress);
        const auto mix=[eased](int from,int to) { return qRound(from+(to-from)*eased); };
        value.current=QColor(mix(value.from.red(),wanted.red()),mix(value.from.green(),wanted.green()),
            mix(value.from.blue(),wanted.blue()),mix(value.from.alpha(),wanted.alpha()));
        if(progress<1 && !animationQueued) { animationQueued=true;QTimer::singleShot(16,this,[this] { animationQueued=false;update(); }); }
        return value.current;
    }
    bool belongs(const QToolButton *button) const {
        for(const QWidget *ancestor=button->parentWidget();ancestor;ancestor=ancestor->parentWidget())
            if(const auto *bar=qobject_cast<const QToolBar *>(ancestor)) return bar==toolbar;
        return false;
    }
    void synchronize() {
        if(!toolbar) return;
        setGeometry(toolbar->rect());
        for(QToolButton *button:toolbar->findChildren<QToolButton *>()) if(belongs(button)) {
            prepareToolbarMenuButton(button);
            if(observed.contains(button)) continue;
            observed.insert(button);button->installEventFilter(this);
            QObject::connect(button,&QToolButton::toggled,this,QOverload<>::of(&QWidget::update));
            QObject::connect(button,&QToolButton::pressed,this,QOverload<>::of(&QWidget::update));
            QObject::connect(button,&QToolButton::released,this,QOverload<>::of(&QWidget::update));
            QObject::connect(button,&QObject::destroyed,this,[this,button] { observed.remove(button);transitions.remove(button);update(); });
        }
        lower();show();update();
    }
};

void prepareToolbarCards(QToolBar *toolbar) {
    if(!toolbar->findChild<QWidget *>(QStringLiteral("MacLightToolbarCards"),Qt::FindDirectChildrenOnly)) new ToolbarCardLayer(toolbar);
}

class MacStyle final : public QProxyStyle {
public:
    explicit MacStyle() : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}
    int styleHint(StyleHint hint,const QStyleOption *option=nullptr,const QWidget *widget=nullptr,QStyleHintReturn *data=nullptr) const override {
        if(hint==QStyle::SH_Widget_Animate || hint==QStyle::SH_Widget_Animation_Duration) {
            for(const QWidget *ancestor=widget;ancestor;ancestor=ancestor->parentWidget()) {
                if(ancestor->objectName()==QStringLiteral("ServerTreeView") || ancestor->property("maclightRole").toString()==QStringLiteral("server-tree")) return 0;
            }
        }
        return QProxyStyle::styleHint(hint,option,widget,data);
    }
    void drawItemText(QPainter *painter,const QRect &rect,int flags,const QPalette &palette,bool enabled,const QString &text,QPalette::ColorRole role=QPalette::NoRole) const override {
        const QWidget *widget=painter && painter->device() && painter->device()->devType()==QInternal::Widget ? static_cast<QWidget *>(painter->device()) : nullptr;
        QProxyStyle::drawItemText(painter,rect,flags,palette,enabled,displayText(text,widget),role);
    }
    void drawControl(ControlElement element,const QStyleOption *option,QPainter *painter,const QWidget *widget=nullptr) const override {
        if(element==CE_ToolButtonLabel && widget) {
            if(const auto *button=qstyleoption_cast<const QStyleOptionToolButton *>(option)) {
                QStyleOptionToolButton rendered=*button;
                if(toolbarMenuButton(widget)) {
                    // 外层 Qt 样式只在独立菜单子区域画一次箭头，标签内部不再叠画。
                    rendered.features&=~(QStyleOptionToolButton::HasMenu|QStyleOptionToolButton::MenuButtonPopup|QStyleOptionToolButton::PopupDelay);
                }
                if(widget->objectName()==QStringLiteral("AwayButton") || widget->objectName()==QStringLiteral("SpeakerMuteButton"))
                    rendered.iconSize=QSize(24,24);
                QProxyStyle::drawControl(element,&rendered,painter,widget);
                bool toolbar=false;
                for(const QWidget *parent=widget->parentWidget();parent;parent=parent->parentWidget())
                    toolbar=toolbar || qobject_cast<const QToolBar *>(parent);
                if(toolbar && painter && rendered.toolButtonStyle==Qt::ToolButtonIconOnly && !rendered.icon.isNull()
                    && rendered.state.testFlag(State_Enabled)
                    && (rendered.state.testFlag(State_MouseOver) || rendered.state.testFlag(State_On) || rendered.state.testFlag(State_Sunken))) {
                    // 在同一目标设备再次绘制原矢量路径；只加深原色，不改图标形状或状态语义。
                    painter->save();
                    painter->setCompositionMode(QPainter::CompositionMode_Multiply);
                    QProxyStyle::drawControl(element,&rendered,painter,widget);
                    painter->restore();
                }
                return;
            }
        } else if(element==CE_ComboBoxLabel) {
            if(const auto *combo=qstyleoption_cast<const QStyleOptionComboBox *>(option)) {
                QStyleOptionComboBox rendered=*combo;
                rendered.currentText=displayText(rendered.currentText,widget);
                QProxyStyle::drawControl(element,&rendered,painter,widget); return;
            }
        } else if(element==CE_ItemViewItem) {
            if(const auto *item=qstyleoption_cast<const QStyleOptionViewItem *>(option)) {
                QStyleOptionViewItem rendered=*item;
                rendered.text=displayText(rendered.text,widget);
                QProxyStyle::drawControl(element,&rendered,painter,widget); return;
            }
        }
        QProxyStyle::drawControl(element,option,painter,widget);
    }
    QPixmap generatedIconPixmap(QIcon::Mode mode,const QPixmap &pixmap,const QStyleOption *option) const override {
        const QPixmap replacement=statePixmap(mode,pixmap);
        return replacement.isNull() ? QProxyStyle::generatedIconPixmap(mode,pixmap,option) : replacement;
    }
    QIcon standardIcon(StandardPixmap pixmap,const QStyleOption *option=nullptr,const QWidget *widget=nullptr) const override {
        const QIcon replacement=standardIconFor(pixmap);
        return replacement.isNull() ? QProxyStyle::standardIcon(pixmap,option,widget) : replacement;
    }
};

class UiController final : public QObject {
public:
    explicit UiController(QObject *parent) : QObject(parent) {
        root=QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("ui_layer"));
        resourceLoaded=QResource::registerResource(root+QStringLiteral("/MacLight.rcc"));
        if(!resourceLoaded) return;
        stylesheet=readText(QStringLiteral(":/maclight/main.qss"));
        chatStyle=readText(QStringLiteral(":/maclight/chat.css"));
        const QJsonObject theme=QJsonDocument::fromJson(readText(QStringLiteral(":/maclight/theme.json")).toUtf8()).object();
        standardPixmaps=theme.value(QStringLiteral("icons")).toObject().value(QStringLiteral("standardPixmaps")).toObject();
        const QJsonObject colors=theme.value(QStringLiteral("colors")).toObject();
        auto color=[&colors](const char *key,QColor &target) {
            const QColor value(colors.value(QString::fromLatin1(key)).toString());
            if(value.isValid()) target=value;
        };
        color("window",appearance.window); color("text",appearance.text);
        color("accent",appearance.accent); color("selection",appearance.selection);
        color("surface",appearance.surface); color("disabled",appearance.disabled); color("border",appearance.border);
        color("captionTop",appearance.captionTop); color("captionBottom",appearance.captionBottom); color("captionIcon",appearance.captionIcon);
        const QString family=theme.value(QStringLiteral("fonts")).toObject().value(QStringLiteral("family")).toString();
        if(!family.isEmpty()) appearance.captionFamily=family;
        const QJsonObject version=QJsonDocument::fromJson(readText(QStringLiteral(":/maclight/skin-version.json")).toUtf8()).object();
        skinVersion=version.value(QStringLiteral("skinVersion")).toString(QStringLiteral("3.7.6"));
        windowTitle=version.value(QStringLiteral("windowTitle")).toString(QStringLiteral("TeamSpeak 3.7.6"));
        clientVersion=version.value(QStringLiteral("clientVersion")).toString(QStringLiteral("3.7.6 [Stable] Windows"));
        author=version.value(QStringLiteral("author")).toString();
        productName=version.value(QStringLiteral("productName")).toString();
        layoutLock=QJsonDocument::fromJson(readText(QStringLiteral(":/maclight/layout-lock.json")).toUtf8()).object();
        appearance.titleHeight=qBound(30,layoutLock.value(QStringLiteral("mainWindow")).toObject().value(QStringLiteral("titleHeight")).toInt(42),60);
        const QJsonObject manifest=QJsonDocument::fromJson(readText(QStringLiteral(":/maclight/icons/icon-manifest.json")).toUtf8()).object();
        const QJsonObject mapping=manifest.value(QStringLiteral("mappings")).toObject();
        for(auto it=mapping.begin();it!=mapping.end();++it) files.insert(it.key(),it.value().toString());
        for(const QJsonValue &entry:manifest.value(QStringLiteral("resources")).toArray()) {
            const QJsonObject resource=entry.toObject();
            if(resource.value(QStringLiteral("preserveSemanticColor")).toBool()) semanticFiles.insert(resource.value(QStringLiteral("file")).toString());
        }
        valid=!stylesheet.isEmpty() && !files.isEmpty();
        if(!valid) return;
        QObject::connect(qApp,&QCoreApplication::aboutToQuit,this,[] {
            removeFrostedControlMotion();removeFrostedMotion();removeFrostedMaterial();stopCaptionRendering();
        });
        // 此入口仅作用于既有自身资料的展示副本；远端资料及真实版本属性不变。
        qApp->setProperty("maclightSelfDisplayVersionReady",MacLightDisplay::installSelfVersion(skinVersion));
        qApp->installEventFilter(this);
        installLocalizationAppearance();
        configureSurfaceSelectionAppearance(theme);
        // 扩展设置与背景独立管理，仅追加入口；原导航、动作及业务参数保持原样。
        installBackgroundAppearance();
        // 主题设置与背景设置存放在同一皮肤目录，须在背景模块之后安装
        installThemeEngine();
        syncAppearanceFromTheme();
        watchTheme(this,[this] { themeChanged(); });
        installFrostedMaterial(theme);
        installFrostedMotion(theme);
        setFrostedMotionFrameProvider(windowVisualFrame);
        installToolbarPopupLayer();
        installSurfaceAppearance();
        installSettingsAppearance();installBookmarkAppearance();
#ifdef MACLIGHT_DEV_PROBE
installDevProbe();
#endif

        installFocusHierarchyAppearance(theme.value(QStringLiteral("focusHierarchy")).toObject());
        // 图标初始化发生在主界面内容填充前，先应用基础样式，再处理后续窗口。
        apply();
        QTimer::singleShot(0,this,[this] { apply(); });
    }
    ~UiController() override {
        stopStatusIconAppearance();
        stopCaptionRendering();
        MacLightDisplay::restoreSelfVersion();
        // 应用退出时先清空全局观察指针，避免样式析构阶段访问已释放对象。
        if(controller==this) controller=nullptr;
    }
    bool isValid() const { return valid; }
    QString iconPackPath() const { return root+QStringLiteral("/MacLight/icons/MacLightIcons.zip"); }
    QIcon standardPixmap(int value) {
        const int index=QStyle::staticMetaObject.indexOfEnumerator("StandardPixmap");
        if(index<0 || value<0 || quint32(value)>=quint32(QStyle::SP_CustomBase)) return {};
        const char *name=QStyle::staticMetaObject.enumerator(index).valueToKey(value);if(!name) return {};
        const QString role=standardPixmaps.value(QString::fromLatin1(name)).toString();
        return role.isEmpty() ? QIcon() : icon(role);
    }
    void setMainWindow(QWidget *window) {
        mainWindow=window;
        // 任务栏与托盘：黑三底图 + 状态角标（与软件图标统一）
        installStatusIconAppearance(window,icon(QStringLiteral("APPLICATION_UI")),[this](const QIcon &value){return userStateRole(value);},[](const QString &role){return statusBadgeIcon(role);});
        requestApply();
        // 原齿轮会在主题应用后的50ms刷新，稍后仅重设原动作的图像。
        QTimer::singleShot(90,this,[this] { apply(); });
    }
    // 频道树五状态使用独立文件名和缓存，其他控件仍读取原共享图标。
    QIcon treeStateIcon(const QString &role) {
        static const QSet<QString> allowed={QStringLiteral("AWAY"),QStringLiteral("PLAYER_OFF"),QStringLiteral("PLAYER_ON"),QStringLiteral("INPUT_MUTED"),QStringLiteral("OUTPUT_MUTED")};
        if(!allowed.contains(role)) return icon(role);
        const auto found=treeIcons.constFind(role);if(found!=treeIcons.cend()) return found.value();
        QFile map(QStringLiteral(":/maclight/icons/tree-status-map.json"));
        if(!map.open(QIODevice::ReadOnly)) return icon(role);
        const QString file=QJsonDocument::fromJson(map.readAll()).object().value(QStringLiteral("mappings")).toObject().value(role).toString();
        if(!QRegularExpression(QStringLiteral("^tree_status_[a-z_]+\\.svg$")).match(file).hasMatch()) return icon(role);
        const QString prefix=QStringLiteral(":/maclight/icons/tree-status/");
        if(!QFile::exists(prefix+file)) return icon(role);
        const QIcon result(new VectorIconEngine(prefix,file,true));treeIcons.insert(role,result);return result;
    }
    QIcon icon(const QString &role) {
        const auto cached=icons.constFind(role);
        if(cached!=icons.cend()) return cached.value();
        const QString file=role==QStringLiteral("APPLICATION_UI") ? QStringLiteral("client.svg") : files.value(role);
        if(file.isEmpty()) return QIcon();
        const QString prefix=role==QStringLiteral("APPLICATION_UI") ? QStringLiteral(":/maclight/app-icon/") : QStringLiteral(":/maclight/icons/");
        const bool semantic=role==QStringLiteral("APPLICATION_UI") || semanticFiles.contains(file);
        const QIcon result(new VectorIconEngine(prefix,file,semantic,role==QStringLiteral("APPLICATION_UI") ? 24 : 0));
        icons.insert(role,result); ownKeys.insert(result.cacheKey());
        return result;
    }
    QString userStateRole(const QIcon &value) {
        if(value.isNull() || matching) return QString();
        QScopedValueRollback<bool> guard(matching,true);
        const QStringList states={QStringLiteral("PLAYER_OFF"),QStringLiteral("PLAYER_ON"),QStringLiteral("PLAYER_COMMANDER_OFF"),QStringLiteral("PLAYER_COMMANDER_ON"),QStringLiteral("PLAYER_WHISPER"),QStringLiteral("INPUT_MUTED"),QStringLiteral("INPUT_MUTED_LOCAL"),QStringLiteral("HARDWARE_INPUT_MUTED"),QStringLiteral("OUTPUT_MUTED"),QStringLiteral("HARDWARE_OUTPUT_MUTED"),QStringLiteral("AWAY")};
        for(const QString &state:states) if(icon(state).cacheKey()==value.cacheKey()) return state;
        const QString found=match(value.pixmap(QSize(16,16),QIcon::Normal,QIcon::Off));
        return states.contains(found) ? found : QString();
    }
    QPixmap variant(QIcon::Mode mode,const QPixmap &source) {
        if(!valid || source.isNull() || matching) return QPixmap();
        matching=true;
        const QString role=match(source);
        QPixmap output;
        if(!role.isEmpty()) {
            const QString state=semanticFiles.contains(files.value(role)) ? QString() : mode==QIcon::Active ? QStringLiteral("hover/") : mode==QIcon::Selected ? QStringLiteral("selected/") : mode==QIcon::Disabled ? QStringLiteral("disabled/") : QString();
            QSvgRenderer renderer(QStringLiteral(":/maclight/icons/")+state+files.value(role));
            if(renderer.isValid()) {
                output=QPixmap(source.size());
                output.setDevicePixelRatio(source.devicePixelRatio());
                output.fill(Qt::transparent);
                QPainter painter(&output);
                painter.setRenderHint(QPainter::Antialiasing,true);
                renderer.render(&painter,QRectF(QPointF(),QSizeF(source.size())/source.devicePixelRatio()));
            }
        }
        matching=false;
        return output;
    }
protected:
    bool eventFilter(QObject *watched,QEvent *event) override {
        if(!valid || applying || frostedSamplingActive() || frostedMotionSamplingActive()) return false;
        // 3.7.13：Qt 在窗口真正出现在屏幕之前发出 Show 事件。此时立即接管标题栏与边框，
        // 新窗口第一次出现就是自绘样式；以前排队到下一轮才接管，窗口会先以系统原生标题栏显示约 0.2 秒（打开设置等窗口时闪烁）。
        // 放在下面“界面层自建控件”判断之前：导入旧配置、外观设置等界面层自己的窗口同样需要。
        if(event->type()==QEvent::Show) if(auto *window=qobject_cast<QWidget *>(watched)) if(window->isWindow()) { prepareFrame(window); cloakUntilPainted(window); }
        // 界面层自己创建的控件（MacLight* 与背景画布）发出的样式事件不再触发全局重算，避免周期性重绘与闪烁
        if(auto *own=qobject_cast<QWidget *>(watched)) {
            const QString name=own->objectName();
            if(name.startsWith(QLatin1String("MacLight")) || name==QLatin1String("maclightBackgroundCanvas")) return false;
        }
        switch(event->type()) {
        case QEvent::Show:
            requestApply(); break;
        case QEvent::Polish: case QEvent::WinIdChange:
        case QEvent::ChildAdded: case QEvent::ActionAdded: case QEvent::ActionChanged:
        case QEvent::StyleChange: case QEvent::PaletteChange: case QEvent::ApplicationPaletteChange:
        case QEvent::LanguageChange: case QEvent::WindowStateChange: case QEvent::ScreenChangeInternal:
            Q_UNUSED(watched);
            requestApply(); break;
        default: break;
        }
        return false;
    }
private:
    QString root,stylesheet,chatStyle,skinVersion,windowTitle,clientVersion,author,productName;
    QJsonObject layoutLock,standardPixmaps;
    bool resourceLoaded=false,valid=false,applying=false,queued=false,matching=false;
    QPointer<QWidget> mainWindow;
    QPointer<MacStyle> style;
    QHash<QString,QString> files;
    QHash<QString,QIcon> icons;
    QHash<QString,QIcon> treeIcons;
    QSet<qint64> ownKeys;
    QSet<QString> semanticFiles;
    QHash<QString,QHash<QByteArray,QString>> fingerprints;
    QHash<qint64,QIcon> replacements;
    QSet<qint64> unmatched;

    void requestApply() {
        if(queued || applying) return;
        queued=true;
        QTimer::singleShot(0,this,[this] { queued=false; apply(); });
    }
    // 标题栏、调色板等原生绘制颜色统一取自主题引擎
    static void syncAppearanceFromTheme() {
        const ThemeColors &theme=themeColors();
        appearance.window=theme.frame; appearance.text=theme.text; appearance.accent=theme.accent;
        appearance.selection=theme.hover; appearance.surface=theme.surface; appearance.disabled=theme.disabled;
        appearance.border=theme.line; appearance.captionTop=theme.frame; appearance.captionBottom=theme.frame;
        appearance.captionIcon=theme.icon;
    }
    void themeChanged() {
        syncAppearanceFromTheme();
        themedRevision=0;
        refreshSurfaceTheme();
        apply();
        // 已显示的窗口立即按新主题重绘，包括自绘标题栏
        for(QWidget *widget:QApplication::topLevelWidgets()) {
            if(!widget->isVisible()) continue;
            if(widget->testAttribute(Qt::WA_WState_Created)) {
                const HWND hwnd=reinterpret_cast<HWND>(widget->winId());
                RedrawWindow(hwnd,nullptr,nullptr,RDW_FRAME|RDW_INVALIDATE|RDW_ALLCHILDREN);
                paintCaption(hwnd);
            }
            for(QWidget *child:widget->findChildren<QWidget *>()) child->update();
            widget->update();
        }
    }
    quint64 themedRevision=0;
    QString themedStylesheet,themedChatStyle;
    void refreshThemedStyles() {
        if(themedRevision==themeRevision() && !themedStylesheet.isEmpty()) return;
        themedRevision=themeRevision();
        themedStylesheet=renderThemeTemplate(stylesheet);
        themedChatStyle=renderThemeTemplate(chatStyle);
    }
    static QByteArray imageHash(const QPixmap &pixmap) {
        const QImage image=pixmap.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        return QCryptographicHash::hash(QByteArray(reinterpret_cast<const char *>(image.constBits()),static_cast<int>(image.sizeInBytes())),QCryptographicHash::Sha256);
    }
    QString match(const QPixmap &pixmap) {
        const QSize size=pixmap.size();
        if(size.width()<8 || size.width()>96 || size.height()<8 || size.height()>96) return QString();
        const QString sizeKey=QString::number(size.width())+QLatin1Char('x')+QString::number(size.height());
        if(!fingerprints.contains(sizeKey)) {
            QHash<QByteArray,QString> index;
            for(auto it=files.cbegin();it!=files.cend();++it) {
                QSvgRenderer svg(QStringLiteral(":/maclight/icons/")+it.value());
                if(!svg.isValid()) continue;
                QPixmap rendered(size);
                rendered.fill(Qt::transparent);
                {
                    QPainter painter(&rendered);
                    painter.setRenderHint(QPainter::Antialiasing,true);
                    svg.render(&painter,QRectF(QPointF(),QSizeF(size)));
                }
                index.insert(imageHash(rendered),it.key());
            }
            fingerprints.insert(sizeKey,index);
        }
        return fingerprints.value(sizeKey).value(imageHash(pixmap));
    }
    QIcon replacement(const QIcon &old) {
        const qint64 key=old.cacheKey();
        if(old.isNull() || ownKeys.contains(key) || unmatched.contains(key)) return QIcon();
        const auto cached=replacements.constFind(key);
        if(cached!=replacements.cend()) return cached.value();
        const bool previousMatching=matching;
        matching=true;
        const QString role=match(old.pixmap(24,QIcon::Normal,QIcon::Off));
        matching=previousMatching;
        if(role.isEmpty()) { unmatched.insert(key); return QIcon(); }
        const QIcon output=icon(role);
        replacements.insert(key,output);
        return output;
    }
    void formatAbout(QWidget *window) {
        if(!window->inherits("AboutDialog")) return;
        const auto labels=window->findChildren<QLabel *>();
        for(QLabel *label:labels) {
            const QString original=label->text();
            // 关于窗口的版本行附带本版作者署名（资料栏的客户端版本不带）
            // 关于窗口：标题行换成产品名（3.7.8 起客户端名为 TeamSpeak Remastered），版本行为“版本 · 作者”（标签宽度固定，写短格式）
            const QString aboutVersion=author.isEmpty() ? clientVersion : (productName.isEmpty() ? clientVersion : skinVersion)+QStringLiteral("  ·  作者 ")+author;
            if(!productName.isEmpty() && original==QStringLiteral("TeamSpeak 3")) {
                label->setText(productName);
            } else if((original.startsWith(QStringLiteral("3.6.7")) || original.startsWith(QStringLiteral("3.6.2")) || original.startsWith(skinVersion)) && original!=aboutVersion) {
                if(label->toolTip().isEmpty()) label->setToolTip(original);
                label->setText(aboutVersion);
            } else if(original==QStringLiteral("版本:") || original==QStringLiteral("版本：") || original==QStringLiteral("Version:")) {
                label->setText(QStringLiteral("客户端版本："));
            } else if(original.startsWith(QStringLiteral("For support please visit our "))) {
                QString translated=original;
                translated.replace(QStringLiteral("For support please visit our "),QStringLiteral("获取帮助，请访问我们的"));
                translated.replace(QStringLiteral(">forum</a>"),QStringLiteral(">论坛</a>"));
                label->setText(translated);
            } else if(original.startsWith(QStringLiteral("Copyright "))) {
                QString translated=original;
                translated.replace(0,10,QStringLiteral("版权所有 "));
                label->setText(translated);
            }
            const QPixmap *picture=label->pixmap();
            if(picture && picture->width()>=120 && picture->height()>=120 && (!label->property("_maclight_brand_picture").toBool() || !qFuzzyCompare(label->property("_maclight_brand_dpr").toReal(),label->devicePixelRatioF()))) {
                label->setPixmap(icon(QStringLiteral("APPLICATION_UI")).pixmap(label->window()->windowHandle(),picture->size()/picture->devicePixelRatio()));
                label->setProperty("_maclight_brand_picture",true);
                label->setProperty("_maclight_brand_dpr",label->devicePixelRatioF());
            }
        }
    }
    // 3.7.13：新窗口在第一次绘制完成前，内容区是系统默认的白底，深色界面下会白一下（实测约 40–170ms）。
    // 显示前先让 DWM 隐藏该窗口（DWMWA_CLOAK：窗口照常创建和绘制，只是不合成到屏幕），收到第一次绘制后再显示。
    // 主窗口不处理（启动和从托盘恢复另有过渡），菜单、提示等弹出层不处理；最长 300ms 后无论如何都会显示。
    class FirstPaintReveal final : public QObject {
    public:
        FirstPaintReveal(QWidget *window,HWND hwnd) : QObject(window),hwnd(hwnd) {
            setObjectName(QStringLiteral("maclightFirstPaintReveal"));
            window->installEventFilter(this);
            QTimer::singleShot(300,this,[this] { reveal(); });
        }
        void reveal() {
            if(done) return;
            done=true;
            if(IsWindow(hwnd)) { const BOOL off=FALSE; DwmSetWindowAttribute(hwnd,DWMWA_CLOAK,&off,sizeof(off)); }
            deleteLater();
        }
    protected:
        bool eventFilter(QObject *,QEvent *event) override {
            // 绘制事件处理完后内容才提交到窗口表面，下一轮再取消隐藏
            if(event->type()==QEvent::Paint) QTimer::singleShot(0,this,[this] { reveal(); });
            else if(event->type()==QEvent::Hide) reveal();
            return false;
        }
    private:
        HWND hwnd;
        bool done=false;
    };
    void cloakUntilPainted(QWidget *window) {
        // 注意：Qt 发 Show 事件前已把窗口标记为可见，不能用 isVisible() 判断；是否已在屏幕上以 IsWindowVisible 为准
        if(window==mainWindow || window->inherits("MainWindow")) return;
        const Qt::WindowType type=window->windowType();
        if(type==Qt::Popup || type==Qt::ToolTip || type==Qt::SplashScreen || window->inherits("QMenu")) return;
        if(window->testAttribute(Qt::WA_DontShowOnScreen) || !window->testAttribute(Qt::WA_WState_Created)) return;
        if(window->findChild<QObject *>(QStringLiteral("maclightFirstPaintReveal"),Qt::FindDirectChildrenOnly)) return;
        const HWND hwnd=reinterpret_cast<HWND>(window->winId());
        if(!hwnd || IsWindowVisible(hwnd)) return;
        const BOOL on=TRUE;
        if(FAILED(DwmSetWindowAttribute(hwnd,DWMWA_CLOAK,&on,sizeof(on)))) return;
        new FirstPaintReveal(window,hwnd);
    }
    void prepareFrame(QWidget *window) {
        if(!window->isWindow() || window->windowType()==Qt::Popup || window->windowType()==Qt::ToolTip || window->inherits("QMenu")) return;
        if(!window->testAttribute(Qt::WA_WState_Created)) return;
        const HWND hwnd=reinterpret_cast<HWND>(window->winId());
        if(!hwnd) return;
        // 最小化矩形不能用于反推非客户区边距，否则 Qt 会改写正常还原尺寸。
        // 保留现有边距，等待原恢复事件重新同步；标题按钮表面沿用原隐藏流程。
        if(IsIconic(hwnd) || window->isMinimized()) return;
        // 某些原生工具子窗口未声明 Qt 标题提示，但仍有系统标题栏。
        if(!(window->windowFlags() & Qt::WindowTitleHint) && !(GetWindowLongPtrW(hwnd,GWL_STYLE)&WS_CAPTION)) return;
        // 去掉对话框标题栏的“?”帮助按钮：原客户端几乎没有控件说明，点了后下一次点击会变成“查看说明”，看起来像点击无效
        if(!QCoreApplication::testAttribute(Qt::AA_DisableWindowContextHelpButton)) QCoreApplication::setAttribute(Qt::AA_DisableWindowContextHelpButton,true);
        const LONG_PTR extended=GetWindowLongPtrW(hwnd,GWL_EXSTYLE);
        if(extended & WS_EX_CONTEXTHELP) {
            SetWindowLongPtrW(hwnd,GWL_EXSTYLE,extended & ~LONG_PTR(WS_EX_CONTEXTHELP));
            SetWindowPos(hwnd,nullptr,0,0,0,0,SWP_NOZORDER|SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_FRAMECHANGED);
        }
        if(!GetPropW(hwnd,L"TS3MacLightFrame")) {
            if(SetWindowSubclass(hwnd,frameProc,FrameSubclassId,0)) {
                SetPropW(hwnd,L"TS3MacLightFrame",reinterpret_cast<HANDLE>(1));
                // 关闭系统厚重非客户区绘制；原窗口过程继续处理全部原生交互。
                const DWMNCRENDERINGPOLICY policy=DWMNCRP_DISABLED;
                DwmSetWindowAttribute(hwnd,DWMWA_NCRENDERING_POLICY,&policy,sizeof(policy));
                SetWindowPos(hwnd,nullptr,0,0,0,0,SWP_NOZORDER|SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_FRAMECHANGED);
                RedrawWindow(hwnd,nullptr,nullptr,RDW_FRAME|RDW_INVALIDATE|RDW_NOCHILDREN);
            }
        }
        // 通过当前固定 Qt 版本的原生接口同步边距；不在 Qt 缓存矩形后再改 WM_NCCALCSIZE。
        // Qt 同时维护客户区、尺寸约束和 frameMargins，避免缩放或弹窗底部被裁切。
        if(QWindow *handle=window->windowHandle()) {
            if(QPlatformNativeInterface *native=QGuiApplication::platformNativeInterface()) {
                const QString property=QStringLiteral("WindowsCustomMargins");
                const QMargins previous=native->windowProperty(handle->handle(),property).value<QMargins>();
                RECT bounds{}; POINT origin{};
                if(GetWindowRect(hwnd,&bounds) && ClientToScreen(hwnd,&origin)) {
                    const int nativeTop=origin.y-bounds.top-previous.top();
                    const QMargins desired(previous.left(),captionHeight(hwnd)-nativeTop,previous.right(),previous.bottom());
                    if(previous!=desired) native->setWindowProperty(handle->handle(),property,QVariant::fromValue(desired));
                }
            }
        }
        updateRoundedFrame(hwnd);
        const qreal ratio=window->devicePixelRatioF();RECT materialBounds{};POINT materialClient{};
        if(ratio>0 && GetWindowRect(hwnd,&materialBounds) && ClientToScreen(hwnd,&materialClient)) {
            window->setProperty("maclightFrostedPaintSurface",true);
            attachFrostedSurface(window,qobject_cast<QDialog *>(window) ? FrostedRole::Dialog : FrostedRole::Chrome);
            setFrostedSurfaceBounds(window,QRectF((materialBounds.left-materialClient.x)/ratio,
                (materialBounds.top-materialClient.y)/ratio,(materialBounds.right-materialBounds.left)/ratio,
                (materialBounds.bottom-materialBounds.top)/ratio));
        }
        paintCaption(hwnd);
        fitPresentationWindow(window);
    }
    void prepareMainLayout() {
        auto *window=qobject_cast<QMainWindow *>(mainWindow.data());
        if(!window || !window->isVisible()) return;
        const QJsonObject main=layoutLock.value(QStringLiteral("mainWindow")).toObject();
        const QJsonObject panels=layoutLock.value(QStringLiteral("mainPanels")).toObject();
        if(!window->property("maclightMainLayoutReady").toBool()) {
            applyPresentationLayout(window,layoutLock);
            window->setProperty("maclightMainLayoutReady",true);
        }
        applyWorkspaceLayout(window,layoutLock,[this](const QString &role) { return icon(role); },[this](const QIcon &value) { return userStateRole(value); });
        for(QTextEdit *info:window->findChildren<QTextEdit *>(QStringLiteral("InfoFrame"))) prepareCompactProfile(info);
        prepareConversationActions(window);
        for(QTreeView *tree:window->findChildren<QTreeView *>(QStringLiteral("ServerTreeView"))) {
            tree->setIconSize(QSize(16,16));
            tree->setProperty("maclightRole",QStringLiteral("server-tree"));
            installUserListAppearance(tree,[this](const QIcon &value) { return userStateRole(value); },[this](const QString &role) { return treeStateIcon(role); });
        }
    }
    void apply() {
        if(!valid || applying || !qApp || QCoreApplication::closingDown()) return;
        applying=true;
        // 计数供诊断使用：正常空闲时不应持续增长
        qApp->setProperty("maclightApplyCount",qApp->property("maclightApplyCount").toULongLong()+1);
        if(style.isNull()) { style=new MacStyle; qApp->setStyle(style); }
        QFont applicationFont=qApp->font();
        // 只增加字体绘制质量，保留原生应用字体的布局度量；可见外观由主题样式指定。
        applicationFont.setStyleStrategy(static_cast<QFont::StyleStrategy>(QFont::PreferAntialias|QFont::PreferQuality));
        applicationFont.setHintingPreference(QFont::PreferFullHinting);
        if(qApp->font()!=applicationFont) qApp->setFont(applicationFont);
        refreshThemedStyles();
        if(qApp->styleSheet()!=themedStylesheet) qApp->setStyleSheet(themedStylesheet);
        const QIcon applicationIcon=icon(QStringLiteral("APPLICATION_UI"));
        const QIcon windowStatusIcon=statusWindowIcon(applicationIcon);
        if(qApp->windowIcon().cacheKey()!=windowStatusIcon.cacheKey()) qApp->setWindowIcon(windowStatusIcon);
        QPalette palette=qApp->palette();
        const ThemeColors &theme=themeColors();
        palette.setColor(QPalette::Window,theme.frame);
        palette.setColor(QPalette::Base,theme.surface);
        palette.setColor(QPalette::AlternateBase,theme.surface2);
        palette.setColor(QPalette::WindowText,theme.text);
        palette.setColor(QPalette::Text,theme.text);
        palette.setColor(QPalette::ButtonText,theme.text);
        palette.setColor(QPalette::Button,theme.surface2);
        palette.setColor(QPalette::Highlight,theme.selection);
        palette.setColor(QPalette::HighlightedText,theme.text);
        palette.setColor(QPalette::Link,theme.accent);
        palette.setColor(QPalette::ToolTipBase,theme.surface2);
        palette.setColor(QPalette::ToolTipText,theme.text);
        palette.setColor(QPalette::PlaceholderText,theme.faint);
        palette.setColor(QPalette::Disabled,QPalette::Text,theme.disabled);
        palette.setColor(QPalette::Disabled,QPalette::ButtonText,theme.disabled);
        palette.setColor(QPalette::Disabled,QPalette::WindowText,theme.disabled);
        if(qApp->palette()!=palette) qApp->setPalette(palette);
        const auto widgets=QApplication::allWidgets();
        QSet<QAction *> actions;
        for(QWidget *widget:widgets) {
            if(qobject_cast<QAbstractButton *>(widget) || qobject_cast<QComboBox *>(widget)) installFrostedControlMotion(widget);
            // B 方案为平面实色：不再为菜单栏、工具栏、状态栏、设置导航挂毛玻璃表面，也不绘制聊天气泡底板
            if(widget->inherits("ChatLineEdit")) if(auto *edit=qobject_cast<QTextEdit *>(widget)) installFrostedChatCaret(edit,themeColors().accent);
            if(auto *toolbar=qobject_cast<QToolBar *>(widget)) prepareToolbarCards(toolbar);
            if(qobject_cast<QMenuBar *>(widget) || qobject_cast<QMenu *>(widget)) {
                QFont font=widget->font();
                if(font.weight()!=QFont::Normal) { font.setWeight(QFont::Normal); widget->setFont(font); }
            }
            for(QAction *action:widget->actions()) actions.insert(action);
            if(auto *button=qobject_cast<QAbstractButton *>(widget)) {
                const bool branded=button->text().contains(QStringLiteral("Overwolf"),Qt::CaseInsensitive) || button->toolTip().contains(QStringLiteral("Overwolf"),Qt::CaseInsensitive) || button->objectName().contains(QStringLiteral("Overwolf"),Qt::CaseInsensitive);
                const QIcon value=branded ? icon(QStringLiteral("ADDON")) : replacement(button->icon());
                if(!value.isNull() && button->icon().cacheKey()!=value.cacheKey()) button->setIcon(value);
            }
            if(auto *box=qobject_cast<QDialogButtonBox *>(widget)) {
                const QPair<QDialogButtonBox::StandardButton,QString> labels[]={
                    {QDialogButtonBox::Ok,QStringLiteral("确定")},{QDialogButtonBox::Cancel,QStringLiteral("取消")},
                    {QDialogButtonBox::Apply,QStringLiteral("应用")},{QDialogButtonBox::Close,QStringLiteral("关闭")},
                    {QDialogButtonBox::Yes,QStringLiteral("是")},{QDialogButtonBox::No,QStringLiteral("否")},
                    {QDialogButtonBox::YesToAll,QStringLiteral("全部是")},{QDialogButtonBox::NoToAll,QStringLiteral("全部否")},
                    {QDialogButtonBox::Save,QStringLiteral("保存")},{QDialogButtonBox::Open,QStringLiteral("打开")},
                    {QDialogButtonBox::SaveAll,QStringLiteral("全部保存")},{QDialogButtonBox::Discard,QStringLiteral("放弃")},
                    {QDialogButtonBox::Reset,QStringLiteral("重置")},{QDialogButtonBox::RestoreDefaults,QStringLiteral("恢复默认")},
                    {QDialogButtonBox::Help,QStringLiteral("帮助")},{QDialogButtonBox::Retry,QStringLiteral("重试")},
                    {QDialogButtonBox::Ignore,QStringLiteral("忽略")},{QDialogButtonBox::Abort,QStringLiteral("中止")}
                };
                for(const auto &entry:labels) if(auto *button=box->button(entry.first)) if(button->text()!=entry.second) {
                    // 只替换展示文字，保留原按钮由助记符或显式设置得到的快捷键。
                    const QKeySequence shortcut=button->shortcut();
                    button->setText(entry.second);
                    if(!shortcut.isEmpty() && button->shortcut()!=shortcut) button->setShortcut(shortcut);
                }
            }
            if(auto *combo=qobject_cast<QComboBox *>(widget)) {
                if(combo->objectName()==QStringLiteral("comboBoxVadMode") && combo->count()==3 && combo->itemText(0)==QStringLiteral("Automatic") && combo->itemText(1)==QStringLiteral("Volume Gate") && combo->itemText(2)==QStringLiteral("Hybrid")) {
                    bool capture=false;
                    for(QWidget *ancestor=combo->parentWidget();ancestor;ancestor=ancestor->parentWidget()) capture=capture || ancestor->inherits("CaptureSoundSetupDialog");
                    if(capture) {
                        QAbstractItemView *view=combo->view();
                        QAbstractItemDelegate *original=view->itemDelegate();
                        if(original && !original->property("maclightTextDisplayDelegate").toBool()) view->setItemDelegate(new TextDisplayDelegate(view,original,false));
                    }
                }
            }
            if(auto *label=qobject_cast<QLabel *>(widget)) {
                if(label->objectName()==QStringLiteral("OptionsHeadlineTitleLabel") && label->text()==QStringLiteral("myTeamSpeak")) label->setText(QStringLiteral("我的账号"));
            }
            if(auto *group=qobject_cast<QGroupBox *>(widget)) {
                if(group->title()==QStringLiteral("myTeamSpeak账号") || group->title()==QStringLiteral("myTeamSpeak 账号")) group->setTitle(QStringLiteral("我的账号"));
            }
            if(auto *navigation=qobject_cast<QListWidget *>(widget)) {
                // 保留全部十三项的模型、名称、索引与当前页，单独处理图像和中文绘制。
                if(navigation->count()==13 && navigation->item(0)->text()==QStringLiteral("基本设置") && navigation->item(3)->text()==QStringLiteral("输入")) {
                    if(navigation->item(0)->icon().cacheKey()!=applicationIcon.cacheKey()) navigation->item(0)->setIcon(applicationIcon);
                    QAbstractItemDelegate *original=navigation->itemDelegate();
                    if(original && !original->property("maclightTextDisplayDelegate").toBool()) navigation->setItemDelegate(new TextDisplayDelegate(navigation,original,true));
                }
            }
            if(auto *text=qobject_cast<QTextEdit *>(widget)) {
                if(text->document()->defaultStyleSheet()!=themedChatStyle) text->document()->setDefaultStyleSheet(themedChatStyle);
                // 聊天记录与资料文本：修正原客户端写入的低对比度文字颜色
                if(text->objectName()==QStringLiteral("InfoFrame") || text->inherits("ChatTab")) installReadableText(text);
                if(text->objectName()==QStringLiteral("InfoFrame")) {
                    installInfoIconAppearance(text);
                    prepareCompactProfile(text);
                    QTextDocument *document=text->document();
                    if(!document->property("maclightInfoDocumentHook").toBool()) {
                        connect(document,&QTextDocument::contentsChanged,this,[this] { requestApply(); });
                        document->setProperty("maclightInfoDocumentHook",true);
                    }
                    QTextFrame *frame=text->document()->rootFrame();
                    QTextFrameFormat format=frame->frameFormat();
                    const int marginX=text->property("maclightProfileChatLayout").toBool()?18:29;
                    const int marginY=text->property("maclightProfileChatLayout").toBool()?12:25;
                    if(format.leftMargin()!=marginX || format.rightMargin()!=marginX || format.topMargin()!=marginY || format.bottomMargin()!=marginY) {
                        format.setLeftMargin(marginX); format.setRightMargin(marginX); format.setTopMargin(marginY); format.setBottomMargin(marginY);
                        frame->setFrameFormat(format);
                    }
                    for(QTextTable *table:document->findChildren<QTextTable *>()) {
                        if(table->columns()!=2 || table->rows()<2) continue;
                        QString firstLabel=table->cellAt(0,0).firstCursorPosition().block().text().trimmed();
                        firstLabel.remove(QLatin1Char(':')); firstLabel.remove(QChar(0xFF1A));
                        if(firstLabel!=QStringLiteral("客户端版本") && firstLabel!=QStringLiteral("昵称") && firstLabel!=QStringLiteral("Client version") && firstLabel!=QStringLiteral("Nickname")) continue;
                        QTextTableFormat tableFormat=table->format();
                        const auto widths=tableFormat.columnWidthConstraints();
                        const qreal labelWidth=text->property("maclightInspector").toBool() ? 76 : 88;
                        if(!widths.isEmpty() && widths[0].type()==QTextLength::FixedLength && qFuzzyCompare(widths[0].rawValue(),labelWidth)) continue;
                        // Qt 富文本不落实此处 CSS 列宽，只更新原表格的展示格式，不替换内容。
                        tableFormat.setColumnWidthConstraints(QVector<QTextLength>{QTextLength(QTextLength::FixedLength,labelWidth),QTextLength(QTextLength::VariableLength,0)});
                        table->setFormat(tableFormat);
                    }
                }
            }
            if(widget->isWindow()) {
                formatAbout(widget);
                if(widget==mainWindow) {
                    if(widget->windowTitle()!=windowTitle) widget->setWindowTitle(windowTitle);
                    if(widget->windowIcon().cacheKey()!=windowStatusIcon.cacheKey()) widget->setWindowIcon(windowStatusIcon);
                }
                prepareFrame(widget);
            }
        }
        for(QAction *action:actions) {
            const bool branded=action->text().contains(QStringLiteral("Overwolf"),Qt::CaseInsensitive) || action->toolTip().contains(QStringLiteral("Overwolf"),Qt::CaseInsensitive) || action->objectName().contains(QStringLiteral("Overwolf"),Qt::CaseInsensitive);
            const QIcon value=branded ? icon(QStringLiteral("ADDON")) : replacement(action->icon());
            if(!value.isNull() && action->icon().cacheKey()!=value.cacheKey()) action->setIcon(value);
        }
        if(mainWindow) {
            const qulonglong address=mainWindow->property("ts3_v3_audio_options_action").toULongLong();
            QAction *gear=reinterpret_cast<QAction *>(address);
            if(gear && !ownKeys.contains(gear->icon().cacheKey())) gear->setIcon(icon(QStringLiteral("SETTINGS")));
            prepareMainLayout();
        }
        applying=false;
    }
};

QPixmap statePixmap(QIcon::Mode mode,const QPixmap &source) { return controller ? controller->variant(mode,source) : QPixmap(); }
QIcon standardIconFor(QStyle::StandardPixmap pixmap) {
    if(!controller) return QIcon();
    const QIcon mapped=controller->standardPixmap(int(pixmap));
    if(!mapped.isNull()) return mapped;
    QString role;
    switch(pixmap) {
    case QStyle::SP_MessageBoxInformation: role=QStringLiteral("MSGBOX_INFORMATION"); break;
    case QStyle::SP_MessageBoxWarning: role=QStringLiteral("WARNING"); break;
    case QStyle::SP_MessageBoxCritical: role=QStringLiteral("ERROR"); break;
    case QStyle::SP_MessageBoxQuestion: role=QStringLiteral("MSGBOX_QUESTION"); break;
    case QStyle::SP_DialogOkButton: case QStyle::SP_DialogApplyButton: role=QStringLiteral("APPLY"); break;
    case QStyle::SP_DialogCancelButton: case QStyle::SP_DialogCloseButton: role=QStringLiteral("CLOSE_BUTTON"); break;
    case QStyle::SP_DialogOpenButton: case QStyle::SP_DirIcon: role=QStringLiteral("SELECTFOLDER"); break;
    case QStyle::SP_TrashIcon: role=QStringLiteral("DELETE"); break;
    case QStyle::SP_MediaPlay: role=QStringLiteral("PLAY"); break;
    case QStyle::SP_MediaStop: role=QStringLiteral("STOP"); break;
    default: break;
    }
    return role.isEmpty() ? QIcon() : controller->icon(role);
}

UiController *ensureController() {
    if(!qApp || QThread::currentThread()!=qApp->thread()) return nullptr;
    if(!controller) {
        static bool creating=false;
        if(creating) return nullptr;
        QScopedValueRollback<bool> creationGuard(creating,true);
        const QString root=QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("ui_layer"));
        if(QFile::exists(root+QStringLiteral("/disabled.flag"))) return nullptr;
        initializeUiDpi();
        controller=new UiController(qApp);
    }
    return controller->isValid() ? controller : nullptr;
}
}

extern "C" __declspec(dllexport) void Ts3UiInitializeIcons(const QString *originalName,const QString *originalPath) noexcept {
    using NativeIconLoader=void (*)(const QString &,const QString &);
    const auto original=reinterpret_cast<NativeIconLoader>(reinterpret_cast<quintptr>(GetModuleHandleW(nullptr))+0x1EEC60);
    // 此处仍调用原生图标加载器，不替换树模型、菜单动作或配置接口。
    try {
        UiController *ui=ensureController();
        if(ui && QFileInfo(ui->iconPackPath()).isReadable()) {
            const QString name=QStringLiteral("MacLightIcons");
            const QString path=ui->iconPackPath();
            original(name,path); return;
        }
    } catch(...) { }
    if(originalName && originalPath) original(*originalName,*originalPath);
}

extern "C" __declspec(dllexport) void Ts3UiInitialize(void *mainWindow) noexcept {
    try { if(auto *ui=ensureController()) ui->setMainWindow(static_cast<QWidget *>(mainWindow)); }
    catch(...) { }
}
