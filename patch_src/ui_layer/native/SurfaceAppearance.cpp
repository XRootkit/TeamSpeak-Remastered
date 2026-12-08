#include "SurfaceAppearance.h"
#include "FrostedMaterial.h"
#include "FrostedMotion.h"
#include "ThemeEngine.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <QtCore/QEvent>
#include <QtCore/QAbstractProxyModel>
#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QRegion>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtWidgets/QAction>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QGraphicsEffect>
#include <QtWidgets/QItemDelegate>
#include <QtWidgets/QMenu>
#include <QtWidgets/QStyledItemDelegate>
#include <QtWidgets/QStyle>
#include <QtWidgets/QTextEdit>
#include <algorithm>

namespace {
QColor surfaceSelection(127,158,181,36);
QColor surfaceText(28,28,30),surfaceMuted(110,110,115),surfaceDisabled(142,142,147),surfaceBorder(255,255,255,56);
constexpr const char *SurfaceProperty="maclightRoundedSurface";
constexpr const char *DecorationProperty="maclightSurfaceDecoration";
const QString StyleBegin=QStringLiteral("/* maclight-surface-begin */");
const QString StyleEnd=QStringLiteral("/* maclight-surface-end */");

// 原弹层使用不透明背景与原生区域，聊天输入区保留已有绘制路径和布局。
const char SurfaceStyle[]=R"QSS(
/* maclight-surface-begin */
QTextEdit#ChatLineEdit[maclightRoundedSurface="true"] {
    background-color: transparent;
    border-color: transparent;
}
QWidget[maclightRoundedSurface="true"][maclightSurfacePopup="true"] { background-color: #F1F2F4; color: #374451; }
QWidget[maclightRoundedSurface="true"][maclightSurfaceCombo="true"] { background-color: #F9FAFB; color: #374451; }
QWidget[maclightRoundedSurface="true"][maclightSurfaceGenericTooltip="true"] { background-color: #F9FAFB; }
QAbstractItemView[maclightSurfacePopup="true"]::item:hover,
QWidget[maclightSurfacePopup="true"] QAbstractItemView::item:hover { background-color: #E7EDF2; color: #374451; }
QAbstractItemView[maclightSurfacePopup="true"]::item:selected,
QWidget[maclightSurfacePopup="true"] QAbstractItemView::item:selected { background-color: #E7EDF2; color: #3D596E; }
QAbstractItemView[maclightSurfacePopup="true"]::item:disabled,
QWidget[maclightSurfacePopup="true"] QAbstractItemView::item:disabled { background-color: transparent; color: #A7B2BC; }
QMenu[maclightRoundedSurface="true"] {
    background-color: #F1F2F4;
    color: #374451;
    border-color: transparent;
    border-top-color: transparent;
    border-bottom-color: transparent;
}
QMenu[maclightRoundedSurface="true"][maclightSurfaceSubmenu="true"] { background-color: #F9FAFB; }
QMenu[maclightRoundedSurface="true"][maclightSurfaceMenuEvenDepth="true"] { background-color: #F1F2F4; }
QMenu[maclightRoundedSurface="true"]::item { color: #374451; }
QMenu[maclightRoundedSurface="true"]::item:selected { color: #3D596E; background-color: #E7EDF2; border-color: #DCE5EC; }
QMenu[maclightRoundedSurface="true"]::item:disabled { color: #A7B2BC; background-color: transparent; }
QTextEdit#ChatLineEdit[maclightRoundedSurface="true"] > QWidget#qt_scrollarea_viewport {
    background-color: transparent;
}
QToolTip[maclightRoundedSurface="true"],
QTipLabel[maclightRoundedSurface="true"],
QWidget#qtooltip_label[maclightRoundedSurface="true"] {
    background-color: #F9FAFB;
    color: #374451;
    border: 1px solid transparent;
    border-radius: 8px;
    padding: 7px 10px;
    font-family: "Microsoft YaHei UI", "Segoe UI";
    font-size: 13px;
    font-weight: 400;
    font-style: normal;
    opacity: 255;
}
QTextEdit#ChatLineEdit[maclightRoundedSurface="true"][helpTextVisible="true"] {
    color: #9BA6AF;
}
/* maclight-surface-end */
)QSS";

QString surfaceStyle(QWidget *widget,bool material=false) {
    QString style=QString::fromUtf8(SurfaceStyle);
    if(material) {
        style.replace(QStringLiteral("background-color: #F1F2F4;"),QStringLiteral("background-color: transparent;"));
        style.replace(QStringLiteral("background-color: #F9FAFB;"),QStringLiteral("background-color: transparent;"));
        const int end=style.indexOf(StyleEnd);
        style.insert(end,QStringLiteral("QWidget[maclightSurfaceFrostedReady=\"true\"] QAbstractItemView, QAbstractItemView[maclightSurfaceFrostedReady=\"true\"], QWidget[maclightSurfaceFrostedReady=\"true\"] QAbstractItemView > QWidget#qt_scrollarea_viewport { background-color: transparent; }\n"));
        style.insert(style.indexOf(StyleEnd),QStringLiteral("QWidget[maclightSurfaceFrostedReady=\"true\"], QToolTip[maclightSurfaceFrostedReady=\"true\"] { background: transparent; border-image: none; border-color: transparent; }\n"));
        // 原弹层可能自带更高优先级的 ID 实色规则；只在真实底板就绪后清掉背景，
        // 使用背景简写同时清除旧底图；保留原边宽、内边距、子控件位置与尺寸。
        static const QRegularExpression identifier(QStringLiteral("\\A[A-Za-z_][A-Za-z0-9_-]*\\z"));
        if(widget && identifier.match(widget->objectName()).hasMatch()) {
            const QString selector=QStringLiteral("#%1[maclightSurfaceFrostedReady=\"true\"]").arg(widget->objectName());
            const QString type=widget->inherits("QTipLabel") ? QStringLiteral("QToolTip") : QStringLiteral("QWidget");
            QString precise=QStringLiteral("%1%2 { background: transparent; border-image: none; color: #374451; border-color: transparent; }\n").arg(type,selector);
            if(qobject_cast<QMenu *>(widget)) precise+=QStringLiteral(
                "QMenu%1 { background: transparent; border-image: none; border-color: transparent; }\n"
                "QMenu%1::item { background-color: transparent; color: #374451; }\n"
                "QMenu%1::item:selected { background-color: #E7EDF2; color: #3D596E; border-color: #DCE5EC; }\n"
                "QMenu%1::item:disabled { background-color: transparent; color: #A7B2BC; }\n").arg(selector);
            if(qobject_cast<QAbstractItemView *>(widget)) precise+=QStringLiteral(
                "QAbstractItemView%1::item:hover, QAbstractItemView%1::item:selected { background-color: #E7EDF2; color: #374451; }\n"
                "QAbstractItemView%1::item:disabled { background-color: transparent; color: #A7B2BC; }\n").arg(selector);
            style.insert(style.indexOf(StyleEnd),precise);
        }
    }
    return resolveSurfaceThemeStyles(style);
}

enum class Kind { Menu, ToolTip, Combo, Chat, Toolbar, GenericToolTip, Popup };

bool managedChatInput(QWidget *widget) {
    if(!widget || widget->objectName()!=QStringLiteral("ChatLineEdit")) return false;
    for(QWidget *parent=widget->parentWidget();parent;parent=parent->parentWidget())
        if(parent->objectName()==QStringLiteral("MainWindowChatWidget")) return true;
    return false;
}

QString withoutSurfaceStyle(QString style) {
    int begin=0;
    while((begin=style.indexOf(StyleBegin))>=0) {
        const int end=style.indexOf(StyleEnd,begin);
        if(end<0) break;
        style.remove(begin,end+StyleEnd.size()-begin);
    }
    return style;
}

bool onGuiThread() {
    return qApp && QThread::currentThread()==qApp->thread();
}

struct PopupEffectState {
    bool saved=false;
    bool fade=false;
    bool animate=false;
    bool fadeMenu=false;
    bool animateMenu=false;
    bool animateCombo=false;
} popupEffects;

void suppressPopupEffects() {
    if(!onGuiThread() || QCoreApplication::closingDown()) return;
    const bool fade=QApplication::isEffectEnabled(Qt::UI_FadeTooltip);
    const bool animate=QApplication::isEffectEnabled(Qt::UI_AnimateTooltip);
    const bool fadeMenu=QApplication::isEffectEnabled(Qt::UI_FadeMenu);
    const bool animateMenu=QApplication::isEffectEnabled(Qt::UI_AnimateMenu);
    const bool animateCombo=QApplication::isEffectEnabled(Qt::UI_AnimateCombo);
    if(!fade && !animate && !fadeMenu && !animateMenu && !animateCombo) return;
    if(!popupEffects.saved) {
        popupEffects.saved=true;popupEffects.fade=fade;popupEffects.animate=animate;
        popupEffects.fadeMenu=fadeMenu;popupEffects.animateMenu=animateMenu;popupEffects.animateCombo=animateCombo;
    }
    // Qt 5 的滚动提示会额外抓取控件并显示 QRollEffect；Windows 淡入则反复修改窗口透明度。
    // 原提示、菜单与下拉使用不透明窗口及圆角区域，避开临时截图表面；开关、标题和工具箱动画不变。
    QApplication::setEffectEnabled(Qt::UI_FadeTooltip,false);
    QApplication::setEffectEnabled(Qt::UI_AnimateTooltip,false);
    QApplication::setEffectEnabled(Qt::UI_FadeMenu,false);
    QApplication::setEffectEnabled(Qt::UI_AnimateMenu,false);
    QApplication::setEffectEnabled(Qt::UI_AnimateCombo,false);
}

void restorePopupEffects() {
    if(!popupEffects.saved) return;
    if(onGuiThread() && !QCoreApplication::closingDown()) {
        // 开启淡入会连带开启滚动标志，因此最后还原滚动值。
        QApplication::setEffectEnabled(Qt::UI_FadeTooltip,popupEffects.fade);
        QApplication::setEffectEnabled(Qt::UI_AnimateTooltip,popupEffects.animate);
        QApplication::setEffectEnabled(Qt::UI_FadeMenu,popupEffects.fadeMenu);
        QApplication::setEffectEnabled(Qt::UI_AnimateMenu,popupEffects.animateMenu);
        QApplication::setEffectEnabled(Qt::UI_AnimateCombo,popupEffects.animateCombo);
    }
    popupEffects={};
}

QMenu *parentMenu(QMenu *menu) {
    QMenu *fallback=qobject_cast<QMenu *>(menu->parentWidget());
    if(QAction *action=menu->menuAction()) for(QWidget *associated:action->associatedWidgets()) {
        auto *candidate=qobject_cast<QMenu *>(associated);
        if(!candidate || candidate==menu) continue;
        if(candidate->isVisible() && candidate->activeAction()==action) return candidate;
        if(!fallback || candidate->isVisible()) fallback=candidate;
    }
    return fallback;
}

int menuDepth(QMenu *menu) {
    QSet<QMenu *> visited;
    int depth=0;
    for(QMenu *parent=parentMenu(menu);parent && !visited.contains(parent) && parent!=menu;parent=parentMenu(parent)) {
        visited.insert(parent);++depth;
    }
    return depth;
}

// 半逻辑像素的灰色细边只绘制在原弹层内部，不扩展尺寸或叠加发光。
class PopupEdge final : public QWidget {
public:
    PopupEdge(QWidget *owner,qreal corner) : QWidget(owner),radius(corner) {
        setObjectName(QStringLiteral("maclightPopupInnerEdge"));setProperty(DecorationProperty,true);
        setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        setStyleSheet(QStringLiteral("QWidget#maclightPopupInnerEdge { background: transparent; border: none; }"));
    }
    void configure(qreal corner) { radius=corner;update(); }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);painter.setBrush(Qt::NoBrush);
        const QColor edge=themeColors().border;
        painter.setPen(QPen(edge,.5));
        painter.drawRoundedRect(QRectF(rect()).adjusted(.25,.25,-.25,-.25),qMax<qreal>(0,radius-.25),qMax<qreal>(0,radius-.25));
    }
private:
    qreal radius;
};

// Qt 5 的旧 QItemDelegate 不绘制悬停背景；仅在通用原弹层补画背景，正文仍由原委托绘制。
class PopupHoverDelegate final : public QStyledItemDelegate {
public:
    PopupHoverDelegate(QAbstractItemView *view,QAbstractItemDelegate *original)
        : QStyledItemDelegate(view),previous(original) {
        setProperty("maclightPopupHoverDelegate",true);
        connect(original,&QAbstractItemDelegate::commitData,this,&QAbstractItemDelegate::commitData);
        connect(original,&QAbstractItemDelegate::closeEditor,this,&QAbstractItemDelegate::closeEditor);
        connect(original,&QAbstractItemDelegate::sizeHintChanged,this,&QAbstractItemDelegate::sizeHintChanged);
    }
    void paint(QPainter *painter,const QStyleOptionViewItem &option,const QModelIndex &index) const override {
        QStyleOptionViewItem rendered=option;
        const bool highlighted=(option.state&QStyle::State_Enabled) && (index.flags()&Qt::ItemIsEnabled)
            && (option.state&(QStyle::State_MouseOver|QStyle::State_Selected));
        if(highlighted) {
            painter->save();painter->setClipRect(option.rect,Qt::IntersectClip);
            painter->fillRect(option.rect,surfaceSelection);painter->restore();
            if(option.state&QStyle::State_Selected) for(QPalette::ColorGroup group:{QPalette::Active,QPalette::Inactive,QPalette::Disabled}) {
                // 保留原选中图标取色及状态，只阻止旧委托在背景和文字矩形重复叠加半透明底色。
                QBrush brush=rendered.palette.brush(group,QPalette::Highlight);brush.setStyle(Qt::NoBrush);
                rendered.palette.setBrush(group,QPalette::Highlight,brush);
            }
        }
        if(previous) previous->paint(painter,rendered,index);
        else QStyledItemDelegate::paint(painter,rendered,index);
    }
    QSize sizeHint(const QStyleOptionViewItem &option,const QModelIndex &index) const override {
        return previous ? previous->sizeHint(option,index) : QStyledItemDelegate::sizeHint(option,index);
    }
    QVector<int> paintingRoles() const override { return previous ? previous->paintingRoles() : QStyledItemDelegate::paintingRoles(); }
    QWidget *createEditor(QWidget *parent,const QStyleOptionViewItem &option,const QModelIndex &index) const override {
        QWidget *editor=previous ? previous->createEditor(parent,option,index) : QStyledItemDelegate::createEditor(parent,option,index);
        if(editor && previous) {
            // 只保留视图安装的本代理，再转发原事件过滤器，避免一次回车触发两次提交。
            editor->removeEventFilter(previous);editors.append(editor);
        }
        return editor;
    }
    void setEditorData(QWidget *editor,const QModelIndex &index) const override { if(previous) previous->setEditorData(editor,index);else QStyledItemDelegate::setEditorData(editor,index); }
    void setModelData(QWidget *editor,QAbstractItemModel *model,const QModelIndex &index) const override { if(previous) previous->setModelData(editor,model,index);else QStyledItemDelegate::setModelData(editor,model,index); }
    void updateEditorGeometry(QWidget *editor,const QStyleOptionViewItem &option,const QModelIndex &index) const override { if(previous) previous->updateEditorGeometry(editor,option,index);else QStyledItemDelegate::updateEditorGeometry(editor,option,index); }
    void destroyEditor(QWidget *editor,const QModelIndex &index) const override { if(previous) previous->destroyEditor(editor,index);else QStyledItemDelegate::destroyEditor(editor,index); }
    bool editorEvent(QEvent *event,QAbstractItemModel *model,const QStyleOptionViewItem &option,const QModelIndex &index) override { return previous ? previous->editorEvent(event,model,option,index) : QStyledItemDelegate::editorEvent(event,model,option,index); }
    bool helpEvent(QHelpEvent *event,QAbstractItemView *view,const QStyleOptionViewItem &option,const QModelIndex &index) override { return previous ? previous->helpEvent(event,view,option,index) : QStyledItemDelegate::helpEvent(event,view,option,index); }
    void restoreEditorFilters() {
        if(previous) for(const auto &editor:editors) if(editor) { editor->removeEventFilter(this);editor->installEventFilter(previous); }
        editors.clear();
    }
protected:
    bool eventFilter(QObject *watched,QEvent *event) override { return previous ? previous->eventFilter(watched,event) : QStyledItemDelegate::eventFilter(watched,event); }
private:
    QPointer<QAbstractItemDelegate> previous;
    mutable QVector<QPointer<QWidget>> editors;
};

struct PopupDelegateState {
    QPointer<QAbstractItemView> view;
    QPointer<QAbstractItemDelegate> original;
    QPointer<PopupHoverDelegate> wrapper;
    QPointer<QWidget> viewport;
    QMetaObject::Connection renamed;
};

class SurfaceEffect final : public QGraphicsEffect {
public:
    SurfaceEffect(QWidget *owner,Kind surfaceKind,qreal corner)
        : QGraphicsEffect(owner),widget(owner),kind(surfaceKind),radius(corner) {
        setObjectName(QStringLiteral("maclightSurfaceEffect"));
        setProperty(DecorationProperty,true);
    }

    void configure(Kind value,qreal corner) { kind=value;radius=corner;update(); }

protected:
    void draw(QPainter *painter) override {
        if(!widget) { drawSource(painter);return; }
        QPoint offset;
        // Qt 原样绘制原控件及其子控件；动作、帮助文本、光标和选择由原控件继续管理。
        const QPixmap source=sourcePixmap(Qt::LogicalCoordinates,&offset,NoPad);
        if(source.isNull()) return;
        const qreal dpr=source.devicePixelRatioF();
        setProperty("maclightSurfaceSourceDpr",dpr);
        setProperty("maclightSurfaceWidgetDpr",widget->devicePixelRatioF());
        setProperty("maclightSurfaceSourcePixels",source.size());
        QImage image(source.size(),QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(dpr);
        image.fill(Qt::transparent);
        const QRectF bounds=QRectF(widget->rect()).translated(-offset);
        const qreal corner=qMax<qreal>(0,qMin(radius,qMin(bounds.width(),bounds.height())/2));
        const ThemeColors &theme=themeColors();
        QColor background=theme.surface;
        QColor border=theme.border;
        const qreal lineWidth=1.0;
        if(kind==Kind::Chat) {
            if(!widget->isEnabled()) { background=theme.surface2; }
            else if(widget->hasFocus()) border=theme.accent;
            else if(widget->underMouse()) border=theme.faint;
        }
        {
            QPainter layer(&image);
            layer.setRenderHint(QPainter::Antialiasing);
            layer.setPen(Qt::NoPen);
            layer.setBrush(background);
            layer.drawRoundedRect(bounds,corner,corner);
            paintFrostedMaterial(layer,widget,bounds);
            layer.drawPixmap(QPoint(),source);
        }
        // 使用原 DPR 的连续 alpha 覆盖率，不把曲线转换为整数 QRegion。
        QImage alpha(source.size(),QImage::Format_ARGB32_Premultiplied);
        alpha.setDevicePixelRatio(dpr);
        alpha.fill(Qt::transparent);
        {
            QPainter mask(&alpha);
            mask.setRenderHint(QPainter::Antialiasing);
            mask.setPen(Qt::NoPen);
            mask.setBrush(Qt::white);
            mask.drawRoundedRect(bounds,corner,corner);
        }
        {
            QPainter layer(&image);
            layer.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            layer.drawImage(QPoint(),alpha);
            layer.setCompositionMode(QPainter::CompositionMode_SourceOver);
            layer.setRenderHint(QPainter::Antialiasing);
            layer.setBrush(Qt::NoBrush);
            layer.setPen(QPen(border,lineWidth));
            const qreal half=lineWidth/2;
            const qreal lineRadius=qMax<qreal>(0,corner-half);
            layer.drawRoundedRect(bounds.adjusted(half,half,-half,-half),lineRadius,lineRadius);
        }
        painter->drawImage(offset,image);
    }

private:
    QPointer<QWidget> widget;
    Kind kind;
    qreal radius;
};

class SurfaceDecoration final : public QObject {
public:
    SurfaceDecoration(QWidget *owner,Kind value,qreal corner)
        : QObject(owner),widget(owner),kind(value),radius(corner),originalStyle(owner->styleSheet()),
          originalTranslucent(owner->testAttribute(Qt::WA_TranslucentBackground)),
          originalNoSystemBackground(owner->testAttribute(Qt::WA_NoSystemBackground)),
          originalOpaquePaint(owner->testAttribute(Qt::WA_OpaquePaintEvent)),
          originalAutoFill(owner->autoFillBackground()), originalPalette(owner->palette()),
          originalMask(owner->mask()), originalOpacity(owner->windowOpacity()),originalCorner(owner->property("maclightSurfaceCornerRadius")) {
        setObjectName(QStringLiteral("maclightSurfaceDecoration"));
        setProperty(DecorationProperty,true);
        preparePopupWindow();
        // 只有原聊天输入区仍用已有绘制效果；原弹层不经过透明缓存或独立阴影窗口。
        if(value==Kind::Chat && !managedChatInput(owner)) {
            effect=new SurfaceEffect(owner,value,corner);
            owner->setGraphicsEffect(effect);
        }
        if(needsInnerEdge(value)) edge=new PopupEdge(owner,corner);
        owner->setProperty(SurfaceProperty,true);
        updateProperties();
        if(!managedChatInput(owner)) { attachFrostedSurface(owner,materialRole(),owner->parentWidget());ownsMaterial=true; }
        refresh();
        if(value!=Kind::Chat) attachFrostedMotion(owner,corner);
    }

    void configure(Kind value,qreal corner) {
        kind=value;radius=corner;if(effect) effect->configure(value,corner);
        if(edge) edge->configure(corner);
        if(!edge && needsInnerEdge(value) && widget) edge=new PopupEdge(widget,corner);
        updateProperties();refresh();
    }

    void refresh() {
        if(!widget || refreshing) return;
        refreshing=true;
        preparePopupWindow();
        updateProperties();
        const bool helpVisible=kind==Kind::Chat && widget->property("helpTextVisible").toBool();
        const bool helpChanged=kind==Kind::Chat && (!helpStateKnown || helpVisible!=lastHelpVisible);
        helpStateKnown=true;
        lastHelpVisible=helpVisible;
        const bool material=managedChatInput(widget) ? widget->property("maclightFrostedReady").toBool() : !frostedMaterialImage(widget).isNull();
        widget->setProperty("maclightSurfaceFrostedReady",material);
        const QString desired=withoutSurfaceStyle(widget->styleSheet()).trimmed()+surfaceStyle(widget,material);
        if(widget->styleSheet()!=desired) {
            widget->setStyleSheet(desired);
            widget->setProperty("maclightSurfaceStyleApplyCount",QVariant::fromValue<qulonglong>(++styleApplications));
        }
        else if(helpChanged || menuStyleDirty) {
            // Qt 5 不会因动态属性自动失效所有样式缓存；只重算颜色选择器，
            // 不写原帮助文档、字符格式、光标或选区。
            widget->style()->unpolish(widget);
            widget->style()->polish(widget);
            widget->update();
        }
        menuStyleDirty=false;
        if(kind==Kind::ToolTip) {
            // 原 QTipLabel 会在首次 Polish 后重新写入系统提示字体，只修正本提示实例。
            QFont font=widget->font();
            font.setFamily(QStringLiteral("Microsoft YaHei UI"));
            font.setFamilies({QStringLiteral("Microsoft YaHei UI"),QStringLiteral("Segoe UI")});
            font.setStyleName(QString());font.setPixelSize(13);font.setWeight(QFont::Normal);font.setItalic(false);
            if(widget->font()!=font) widget->setFont(font);
        }
        if(kind!=Kind::Chat) synchronizePopupSurface();
        refreshPopupDelegates();
        if(edge && widget->isWindow()) { edge->setGeometry(widget->rect());edge->raise();edge->show(); }
        if(effect) effect->update();
        refreshing=false;
    }

    void prepareHiddenPopup() { preparePopupWindow(); }
    bool isRefreshing() const { return refreshing; }
    void refreshMaterial() {
        if(!widget || refreshing) return;
        const bool ready=managedChatInput(widget) ? widget->property("maclightFrostedReady").toBool() : !frostedMaterialImage(widget).isNull();
        if(widget->property("maclightSurfaceFrostedReady").toBool()!=ready) refresh();
        else if(kind!=Kind::Chat) synchronizePopupSurface();
        else if(effect) effect->update();
    }
    void refreshToolTipFont() { if(kind==Kind::ToolTip) refresh(); }
    void refreshPopupSurface() { if(kind!=Kind::Chat) synchronizePopupSurface(); }
    void refreshPopupDelegates() {
        if(delegatesRefreshing || QCoreApplication::closingDown()) return;
        QScopedValueRollback<bool> guard(delegatesRefreshing,true);
        for(int i=delegates.size()-1;i>=0;--i) {
            PopupDelegateState &state=delegates[i];
            const bool own=state.view && state.wrapper && state.view->itemDelegate()==state.wrapper;
            if(!own || !eligiblePopupView(state.view)) {
                if(state.view && state.wrapper && !own && !nativeManagedViews.contains(state.view)) {
                    // 原生代码后来换委托时交回控制权，本层不再覆盖该视图的新委托。
                    QAbstractItemView *view=state.view;nativeManagedViews.insert(view);
                    connect(view,&QObject::destroyed,this,[this,view] { nativeManagedViews.remove(view); });
                }
                retirePopupDelegate(state,true);delegates.removeAt(i);
            } else if(state.viewport!=state.view->viewport()) {
                if(state.viewport) state.viewport->removeEventFilter(this);
                state.viewport=state.view->viewport();if(state.viewport) state.viewport->installEventFilter(this);
            }
        }
        if(!widget || (kind!=Kind::Popup && kind!=Kind::Toolbar) || qobject_cast<QMenu *>(widget.data())) return;
        QList<QAbstractItemView *> views=widget->findChildren<QAbstractItemView *>();
        if(auto *view=qobject_cast<QAbstractItemView *>(widget.data())) views.prepend(view);
        for(QAbstractItemView *view:views) {
            QAbstractItemDelegate *original=view->itemDelegate();
            if(!eligiblePopupView(view) || nativeManagedViews.contains(view) || !original || qobject_cast<QStyledItemDelegate *>(original)
                || !qobject_cast<QItemDelegate *>(original) || original->property("maclightPopupHoverDelegate").toBool()
                ) continue;
            auto *wrapper=new PopupHoverDelegate(view,original);
            const auto renamed=connect(view,&QObject::objectNameChanged,this,[this] { refreshPopupDelegates(); });
            QWidget *viewport=view->viewport();
            delegates.append({view,original,wrapper,viewport,renamed});
            view->installEventFilter(this);if(viewport) viewport->installEventFilter(this);
            view->setItemDelegate(wrapper);
        }
    }

    void restore() {
        if(!widget) return;
        refreshing=true;
        detachFrostedMotion(widget);if(ownsMaterial) detachFrostedSurface(widget);
        for(const auto &state:materialViewports) if(state.widget) {
            state.widget->setAutoFillBackground(state.autoFill);
            state.widget->setAttribute(Qt::WA_OpaquePaintEvent,state.opaque);
        }
        materialViewports.clear();
        QScopedValueRollback<bool> delegateGuard(delegatesRefreshing,true);
        for(PopupDelegateState &state:delegates) retirePopupDelegate(state,true);
        delegates.clear();
        widget->setProperty(SurfaceProperty,false);
        widget->setProperty("maclightSurfacePopup",false);
        widget->setProperty("maclightSurfaceCombo",false);
        widget->setProperty("maclightSurfaceGenericTooltip",false);
        widget->setProperty("maclightSurfaceSubmenu",false);
        widget->setProperty("maclightSurfaceMenuEvenDepth",false);
        widget->setProperty("maclightSurfaceCornerRadius",originalCorner);
        widget->setProperty("maclightSurfaceFrostedReady",QVariant());
        widget->setStyleSheet(originalStyle);
        if(effect) { widget->setGraphicsEffect(nullptr);effect=nullptr; }
        if(edge) { delete edge;edge=nullptr; }
        if(kind!=Kind::Chat) {
            widget->setAttribute(Qt::WA_TranslucentBackground,originalTranslucent);
            widget->setAttribute(Qt::WA_NoSystemBackground,originalNoSystemBackground);
            widget->setAttribute(Qt::WA_OpaquePaintEvent,originalOpaquePaint);
        }
        if(kind!=Kind::Chat) {
            widget->setPalette(originalPalette);
            widget->setAutoFillBackground(originalAutoFill);
            widget->setWindowOpacity(originalOpacity);
            if(originalMask.isEmpty()) widget->clearMask();
            else widget->setMask(originalMask);
        }
        refreshing=false;
    }

protected:
    bool eventFilter(QObject *,QEvent *event) override {
        // setModel 没有公开的变更信号；在原 viewport 开始绘制前核对，不在委托 paint 栈内销毁自身。
        if(event->type()==QEvent::Paint || event->type()==QEvent::ParentChange
            || event->type()==QEvent::Show || event->type()==QEvent::LayoutRequest) refreshPopupDelegates();
        return false;
    }

private:
    QPointer<QWidget> widget;
    QPointer<SurfaceEffect> effect;
    QPointer<PopupEdge> edge;
    QVector<PopupDelegateState> delegates;
    QSet<QAbstractItemView *> nativeManagedViews;
    Kind kind;
    qreal radius;
    QString originalStyle;
    bool originalTranslucent=false;
    bool originalNoSystemBackground=false;
    bool originalOpaquePaint=false;
    bool originalAutoFill=false;
    QPalette originalPalette;
    QRegion originalMask;
    qreal originalOpacity=1.0;
    QVariant originalCorner;
    bool refreshing=false;
    QRect maskBounds;QRegion cachedMask;qreal maskCorner=-1;qulonglong styleApplications=0,maskApplications=0;
    bool helpStateKnown=false;
    bool lastHelpVisible=false;
    bool menuStyleDirty=false;
    bool delegatesRefreshing=false;
    bool ownsMaterial=false;
    struct ViewportState { QPointer<QWidget> widget;bool autoFill=false,opaque=false; };
    QVector<ViewportState> materialViewports;

    FrostedRole materialRole() const {
        if(kind==Kind::Menu) return FrostedRole::Menu;
        if(kind==Kind::ToolTip || kind==Kind::GenericToolTip) return FrostedRole::ToolTip;
        return kind==Kind::Chat ? FrostedRole::Input : FrostedRole::Panel;
    }

    bool materialViewEligible(QAbstractItemView *view) const {
        if(!view || view->window()!=widget || view->inherits("ServerTreeView") || view->objectName()==QStringLiteral("ServerTreeView")) return false;
        QSet<QAbstractItemModel *> visited;
        for(QAbstractItemModel *model=view->model();model && !visited.contains(model);) {
            visited.insert(model);if(model->inherits("TreeModel")) return false;
            auto *proxy=qobject_cast<QAbstractProxyModel *>(model);model=proxy ? proxy->sourceModel() : nullptr;
        }
        return true;
    }

    bool eligiblePopupView(QAbstractItemView *view) const {
        if(!widget || !widget->isWindow() || (kind!=Kind::Popup && kind!=Kind::Toolbar)
            || qobject_cast<QMenu *>(widget.data()) || !view || view->window()!=widget
            || (view!=widget && !widget->isAncestorOf(view))
            || view->inherits("ServerTreeView") || view->objectName()==QStringLiteral("ServerTreeView")) return false;
        QSet<QAbstractItemModel *> visited;
        for(QAbstractItemModel *model=view->model();model && !visited.contains(model);) {
            visited.insert(model);if(model->inherits("TreeModel")) return false;
            auto *proxy=qobject_cast<QAbstractProxyModel *>(model);model=proxy ? proxy->sourceModel() : nullptr;
        }
        return true;
    }

    void retirePopupDelegate(PopupDelegateState &state,bool deferred) {
        if(state.view) state.view->removeEventFilter(this);
        if(state.viewport) state.viewport->removeEventFilter(this);
        disconnect(state.renamed);
        if(state.view && state.wrapper && state.view->itemDelegate()==state.wrapper) {
            // 原委托若已被原生代码销毁，采用同等标准 Qt 后备，避免留下悬空的默认委托。
            state.view->setItemDelegate(state.original ? state.original.data() : new QStyledItemDelegate(state.view));
            if(state.original) state.wrapper->restoreEditorFilters();
        }
        if(state.wrapper) {
            if(deferred) state.wrapper->deleteLater();else delete state.wrapper;
        }
    }

    static bool needsInnerEdge(Kind value) {
        return value==Kind::Menu || value==Kind::ToolTip || value==Kind::Combo || value==Kind::Toolbar || value==Kind::GenericToolTip || value==Kind::Popup;
    }

    void preparePopupWindow() {
        if(kind==Kind::Chat || !widget || !widget->isWindow() || widget->isVisible()) return;
        suppressPopupEffects();
        // 首次 Polish 尚未创建 HWND，此时去掉系统阴影并选择不透明窗口。
        // 圆角由原生窗口区域裁切，不再依赖分层窗口背板或逐像素透明合成。
        // 已显示的旧提示不重建；等其按原时序隐藏后，下一次显示再使用正确窗口样式。
        const HWND originalHandle=reinterpret_cast<HWND>(widget->internalWinId());
        const bool recreate=originalHandle && (GetClassLongPtrW(originalHandle,GCL_STYLE)&CS_DROPSHADOW);
        const Qt::WindowFlags flags=widget->windowFlags()|Qt::FramelessWindowHint|Qt::NoDropShadowWindowHint;
        if(widget->windowFlags()!=flags) widget->setWindowFlags(flags);
        synchronizePopupSurface();
        if(recreate) if(QWindow *window=widget->windowHandle()) {
            // 已创建窗口的类阴影不会因更新 hint 消失；只在隐藏期重建原 QWindow 的平台表面。
            // 保留原 QWidget、菜单动作、控件归属和尺寸，不修改共享窗口类或输入抓取。
            window->destroy();window->setFlags(widget->windowFlags());window->create();
        }
    }

    QColor popupBackground() const {
        const ThemeColors &theme=themeColors();
        if(auto *menu=qobject_cast<QMenu *>(widget.data())) if(menuDepth(menu)%2) return theme.surface2;
        return theme.surface;
    }

    void synchronizePopupSurface() {
        if(!widget || kind==Kind::Chat || !widget->isWindow() || QCoreApplication::closingDown()) return;
        widget->setAttribute(Qt::WA_TranslucentBackground,false);
        // 保留 Qt 的完整不透明背景清理；不能宣告自行全覆盖后跳过系统底色填充。
        widget->setAttribute(Qt::WA_NoSystemBackground,false);
        widget->setAttribute(Qt::WA_OpaquePaintEvent,false);
        if(QWindow *window=widget->windowHandle()) {
            QSurfaceFormat format=window->format();
            if(format.alphaBufferSize()!=0) { format.setAlphaBufferSize(0);window->setFormat(format); }
        }
        QPalette palette=widget->palette();
        const QColor background=popupBackground();
        const QImage material=frostedMaterialImage(widget);
        const QBrush brush=material.isNull() ? QBrush(background) : QBrush(material);
        palette.setBrush(QPalette::Window,brush);
        palette.setBrush(QPalette::ToolTipBase,brush);
        if(widget->palette()!=palette) widget->setPalette(palette);
        if(!widget->autoFillBackground()) widget->setAutoFillBackground(true);
        if(widget->windowOpacity()!=1.0) widget->setWindowOpacity(1.0);
        if(widget->rect().isEmpty()) return;
        const QRectF bounds(widget->rect());
        const qreal corner=qMax<qreal>(0,qMin(radius,qMin(bounds.width(),bounds.height())/2));
        if(maskBounds!=widget->rect() || !qFuzzyCompare(maskCorner+1,corner+1)) {
            QPainterPath shape;shape.addRoundedRect(bounds,corner,corner);
            cachedMask=QRegion(shape.toFillPolygon().toPolygon()).intersected(widget->rect());
            maskBounds=widget->rect();maskCorner=corner;
        }
        if(widget->mask()!=cachedMask) {
            widget->setMask(cachedMask);
            widget->setProperty("maclightSurfaceMaskApplyCount",QVariant::fromValue<qulonglong>(++maskApplications));
        }
        const bool decorateViews=!material.isNull() && (kind==Kind::Combo || kind==Kind::Toolbar || kind==Kind::Popup);
        for(int index=materialViewports.size()-1;index>=0;--index) {
            const auto &state=materialViewports[index];
            if(!decorateViews || !state.widget || !materialViewEligible(qobject_cast<QAbstractItemView *>(state.widget->parentWidget()))) {
                if(state.widget) { state.widget->setAutoFillBackground(state.autoFill);state.widget->setAttribute(Qt::WA_OpaquePaintEvent,state.opaque); }
                materialViewports.removeAt(index);
            }
        }
        if(decorateViews) {
            QList<QAbstractItemView *> views=widget->findChildren<QAbstractItemView *>();
            if(auto *view=qobject_cast<QAbstractItemView *>(widget.data())) views.prepend(view);
            for(QAbstractItemView *view:views) if(materialViewEligible(view)) {
                QWidget *viewport=view->viewport();if(!viewport) continue;
                const auto found=std::find_if(materialViewports.cbegin(),materialViewports.cend(),[viewport](const ViewportState &state) { return state.widget==viewport; });
                if(found==materialViewports.cend()) materialViewports.append({viewport,viewport->autoFillBackground(),viewport->testAttribute(Qt::WA_OpaquePaintEvent)});
                viewport->setAutoFillBackground(false);viewport->setAttribute(Qt::WA_OpaquePaintEvent,false);
            }
        }
        if(edge && edge->geometry()!=widget->rect()) { edge->setGeometry(widget->rect());edge->raise(); }
    }

    void updateProperties() {
        widget->setProperty("maclightSurfaceCornerRadius",radius);
        widget->setProperty("maclightSurfacePopup",kind==Kind::Toolbar || kind==Kind::Popup);
        widget->setProperty("maclightSurfaceCombo",kind==Kind::Combo);
        widget->setProperty("maclightSurfaceGenericTooltip",kind==Kind::GenericToolTip);
        if(auto *menu=qobject_cast<QMenu *>(widget.data())) {
            const int depth=menuDepth(menu);
            const bool submenu=depth>0, even=submenu && !(depth%2);
            if(widget->property("maclightSurfaceSubmenu").toBool()!=submenu) { widget->setProperty("maclightSurfaceSubmenu",submenu);menuStyleDirty=true; }
            if(widget->property("maclightSurfaceMenuEvenDepth").toBool()!=even) { widget->setProperty("maclightSurfaceMenuEvenDepth",even);menuStyleDirty=true; }
        }
    }
};

class SurfaceLayer final : public QObject {
public:
    explicit SurfaceLayer(QObject *parent) : QObject(parent) {
        setObjectName(QStringLiteral("maclightSurfaceAppearance"));
        suppressPopupEffects();
        qApp->installEventFilter(this);
    }

    ~SurfaceLayer() override {
        if(qApp) qApp->removeEventFilter(this);
        if(!QCoreApplication::closingDown()) {
            const auto copy=decorations;
            decorations.clear();pending.clear();
            for(const auto &decoration:copy) if(decoration) { decoration->restore();delete decoration; }
        }
        restorePopupEffects();
    }
    void refreshSelection() { const auto copy=decorations;for(const auto &decoration:copy) if(decoration) decoration->refresh(); }

    bool decorate(QWidget *widget,Kind kind,qreal radius) {
        if(!widget || widget->property(DecorationProperty).toBool() || creating.contains(widget)) return false;
        if(auto *existing=decorations.value(widget).data()) { existing->configure(kind,radius);return true; }
        // 不覆盖其它原生绘制效果；本层只接管此前没有效果的普通光栅控件。
        if(widget->graphicsEffect() && !widget->graphicsEffect()->property("maclightFrostedMotionOwned").toBool()) return false;
        creating.insert(widget);
        auto *decoration=new SurfaceDecoration(widget,kind,radius);
        creating.remove(widget);
        decorations.insert(widget,decoration);
        connect(widget,&QObject::destroyed,this,[this,widget] { decorations.remove(widget);pending.remove(widget);creating.remove(widget); });
        return true;
    }

    void remove(QWidget *widget) {
        auto decoration=decorations.take(widget);
        pending.remove(widget);
        if(decoration) { decoration->restore();delete decoration; }
    }

    void inspect(QWidget *widget) {
        if(!widget || widget->property(DecorationProperty).toBool() ||
            widget->property("maclightToolbarPopupDecoration").toBool()) return;
        // Qt 自身的临时动画表面不属于原应用弹层；保留非本任务控件的动画实现。
        if(widget->inherits("QAlphaWidget") || widget->inherits("QRollEffect")) return;
        if(widget->property("maclightToolbarPopup").toBool()) decorate(widget,Kind::Toolbar,12);
        else if(qobject_cast<QMenu *>(widget)) decorate(widget,Kind::Menu,12);
        else if(widget->windowType()==Qt::ToolTip && widget->inherits("QTipLabel")) {
            suppressPopupEffects();decorate(widget,Kind::ToolTip,8);
        }
        else if(widget->inherits("QComboBoxPrivateContainer")) decorate(widget,Kind::Combo,12);
        // 通用原生弹层只接管表面，不套用标准 QTipLabel 的字体、内边距或内容尺寸。
        else if(widget->windowType()==Qt::ToolTip) decorate(widget,Kind::GenericToolTip,8);
        else if(widget->windowType()==Qt::Popup) decorate(widget,Kind::Popup,12);
        // B 方案中聊天输入框由全局样式表直接绘制圆角卡片，不再挂载自绘表面
    }

protected:
    bool eventFilter(QObject *watched,QEvent *event) override {
        auto *widget=qobject_cast<QWidget *>(watched);
        if(!widget || widget->property(DecorationProperty).toBool()) return false;
        if(event->type()==QEvent::DynamicPropertyChange) {
            const QByteArray name=static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName();
            if(name.startsWith("maclightFrostedMotion") || name.startsWith("maclightFrostedControl") || name.startsWith("maclightFrostedTail")
                || name.startsWith("maclightFocus") || name.startsWith("maclightSurface") || name==SurfaceProperty) return false;
            if(name.startsWith("maclightFrosted")) {
                if(name=="maclightFrostedRevision" || name=="maclightFrostedReady")
                    if(decorations.contains(widget)) queueRefresh(widget,true);
                return false;
            }
        }
        if(event->type()==QEvent::Polish || event->type()==QEvent::Show) inspect(widget);
        if((event->type()==QEvent::Polish || event->type()==QEvent::Show) && qobject_cast<QAbstractItemView *>(widget))
            if(auto decoration=decorations.value(widget->window())) decoration->refreshPopupDelegates();
        if(decorations.contains(widget)) {
            if(auto decoration=decorations.value(widget)) if(decoration->isRefreshing()) return false;
            if(event->type()==QEvent::FontChange) if(auto decoration=decorations.value(widget)) decoration->refreshToolTipFont();
            if(event->type()==QEvent::Hide) if(auto decoration=decorations.value(widget)) decoration->prepareHiddenPopup();
            // 原控件的 resizeEvent 可能重写外形；每次实际绘制前恢复当前尺寸的圆角区域。
            if(event->type()==QEvent::Paint || event->type()==QEvent::Resize || event->type()==QEvent::Show)
                if(auto decoration=decorations.value(widget)) decoration->refreshPopupSurface();
            switch(event->type()) {
            case QEvent::PaletteChange:queueRefresh(widget,true);break;
            case QEvent::StyleChange: case QEvent::DynamicPropertyChange: case QEvent::ParentChange: case QEvent::ScreenChangeInternal:
                queueRefresh(widget);break;
            default:break;
            }
        }
        // 所有原输入、帮助提示时序、菜单动作与关闭事件继续交给原控件。
        return false;
    }

private:
    QHash<QWidget *,QPointer<SurfaceDecoration>> decorations;
    QHash<QWidget *,bool> pending;
    QSet<QWidget *> creating;

    void queueRefresh(QWidget *widget,bool materialOnly=false) {
        if(pending.contains(widget)) { if(!materialOnly) pending[widget]=true;return; }
        pending.insert(widget,!materialOnly);
        QPointer<QWidget> guarded(widget);
        QTimer::singleShot(0,this,[this,guarded,widget] {
            const bool full=pending.take(widget);
            if(guarded) if(auto decoration=decorations.value(widget)) {
                if(full) decoration->refresh();else decoration->refreshMaterial();
            }
        });
    }
};

QPointer<SurfaceLayer> layer;
}

void configureSurfaceSelectionAppearance(const QJsonObject &) {
    if(!onGuiThread()) return;
    // 颜色统一来自主题引擎；原 theme.json 中的浅色值不再参与
    const ThemeColors &theme=themeColors();
    const bool changed=theme.hover!=surfaceSelection || theme.text!=surfaceText || theme.muted!=surfaceMuted || theme.disabled!=surfaceDisabled || theme.border!=surfaceBorder;
    surfaceSelection=theme.hover;surfaceText=theme.text;surfaceMuted=theme.muted;surfaceDisabled=theme.disabled;surfaceBorder=theme.border;
    if(changed && layer) layer->refreshSelection();
}

QString resolveSurfaceThemeStyles(const QString &original) {
    const ThemeColors &theme=themeColors();
    const auto name=[](const QColor &color) { return color.name(QColor::HexRgb).toUpper(); };
    QString style=original;
    style.replace(QStringLiteral("#E7EDF2"),name(theme.hover));
    for(const char *old:{"#F1F2F4","#F9FAFB","#F7F8FA","#FAFBFC"}) style.replace(QLatin1String(old),name(theme.surface));
    style.replace(QStringLiteral("#374451"),name(theme.text));style.replace(QStringLiteral("#3D596E"),name(theme.text));
    style.replace(QStringLiteral("#536575"),name(theme.muted));style.replace(QStringLiteral("#A7B2BC"),name(theme.disabled));
    style.replace(QStringLiteral("#9BA6AF"),name(theme.faint));
    for(const char *old:{"#D8DEE4","#D2D9E0","#E5E9ED","#CDD5DD","#DCE5EC","#97AEBF"}) style.replace(QLatin1String(old),name(theme.border));
    style.replace(QStringLiteral("#DFE7ED"),name(theme.hover));
    style.replace(QStringLiteral("#7F9EB5"),name(theme.accent));
    return style;
}

// 主题切换后，已挂载圆角表面样式的控件按新色板重新生成样式段
void refreshSurfaceTheme() {
    if(!onGuiThread()) return;
    configureSurfaceSelectionAppearance(QJsonObject());
    for(QWidget *widget:QApplication::allWidgets()) {
        const QString style=widget->styleSheet();
        if(!style.contains(StyleBegin)) continue;
        const QString updated=withoutSurfaceStyle(style)+surfaceStyle(widget,false);
        if(updated!=style) widget->setStyleSheet(updated);
        widget->update();
    }
}

bool installSurfaceAppearance() {
    if(!onGuiThread()) return false;
    if(layer) return true;
    layer=new SurfaceLayer(qApp);
    const auto widgets=QApplication::allWidgets();
    for(QWidget *widget:widgets) layer->inspect(widget);
    return true;
}

bool applyRoundedPopupSurface(QWidget *popup,double radius) {
    if(!onGuiThread() || !popup || !popup->isWindow() || radius<0 || radius>32) return false;
    if(!installSurfaceAppearance()) return false;
    return layer->decorate(popup,Kind::Toolbar,radius);
}

void removeRoundedPopupSurface(QWidget *popup) {
    if(onGuiThread() && layer && popup) layer->remove(popup);
}
