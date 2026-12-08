#include "ToolbarPopup.h"
#include "SurfaceAppearance.h"
#include "FrostedMaterial.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <QtWidgets/QApplication>
#include <QtWidgets/QAction>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QToolBar>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QWidget>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEvent>
#include <QtCore/QHash>
#include <QtCore/QMetaObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QThread>
#include <QtCore/QVariant>
#include <QtGui/QKeyEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

namespace {
constexpr int CornerRadius=12;
constexpr const char *DecorationProperty="maclightToolbarPopupDecoration";
const QString StyleBegin=QStringLiteral("/* maclight-toolbar-popup-begin */");
const QString StyleEnd=QStringLiteral("/* maclight-toolbar-popup-end */");

const char PopupStyle[]=R"QSS(
/* maclight-toolbar-popup-begin */
QWidget[maclightToolbarPopup="true"] {
    background-color: #F1F2F4;
    color: #374451;
    border-color: #D8DEE4;
    border-radius: 12px;
}
QWidget[maclightToolbarPopup="true"] QLabel {
    background-color: transparent;
    color: #536575;
}
QWidget[maclightToolbarPopup="true"] MasterVolumeWidget,
QWidget[maclightToolbarPopup="true"] UserVolumeWidget,
QWidget[maclightToolbarPopup="true"] com--teamspeak--ui--audio--Quick_Audio,
QWidget[maclightToolbarPopup="true"] com--teamspeak--ui--audio--Client_Volume_Mixer {
    background-color: transparent;
}
QMenu[maclightToolbarPopup="true"]::item {
    background-color: transparent;
    border-color: transparent;
    border-radius: 4px;
}
QMenu[maclightToolbarPopup="true"]::item:selected {
    background-color: #E7EDF2;
    border-color: #D8DEE4;
    color: #3D596E;
}
QMenu[maclightToolbarPopup="true"]::item:disabled {
    color: #A7B2BC;
    background-color: transparent;
}
QMenu[maclightToolbarPopup="true"]::separator {
    background-color: #D8DEE4;
}
QWidget[maclightToolbarPopup="true"] QToolButton,
QWidget[maclightToolbarPopup="true"] QPushButton {
    background-color: transparent;
    border-color: transparent;
    color: #536575;
}
QWidget[maclightToolbarPopup="true"] QToolButton:hover,
QWidget[maclightToolbarPopup="true"] QPushButton:hover {
    background-color: #E7EDF2;
    border-color: #D8DEE4;
}
QWidget[maclightToolbarPopup="true"] QToolButton:pressed,
QWidget[maclightToolbarPopup="true"] QPushButton:pressed {
    background-color: #DFE7ED;
    border-color: #D8DEE4;
}
QWidget[maclightToolbarPopup="true"] QSlider {
    background-color: transparent;
    border-color: transparent;
}
QWidget[maclightToolbarPopup="true"] QSlider::groove:horizontal,
QWidget[maclightToolbarPopup="true"] QSlider::groove:vertical {
    background-color: #D8DEE4;
}
QWidget[maclightToolbarPopup="true"] QSlider::handle:horizontal,
QWidget[maclightToolbarPopup="true"] QSlider::handle:vertical {
    background-color: #F9FAFB;
    border-color: #7F9EB5;
}
QWidget[maclightToolbarPopup="true"] QSlider::handle:hover {
    background-color: #E7EDF2;
    border-color: #7F9EB5;
}
QWidget[maclightToolbarPopup="true"] QCheckBox:hover,
QWidget[maclightToolbarPopup="true"] QRadioButton:hover {
    background-color: #E7EDF2;
    border-radius: 4px;
}
/* maclight-toolbar-popup-end */
)QSS";

QString withoutPopupStyle(QString style) {
    int begin;
    while((begin=style.indexOf(StyleBegin))>=0) {
        const int end=style.indexOf(StyleEnd,begin);
        if(end<0) break;
        style.remove(begin,end+StyleEnd.size()-begin);
    }
    return style;
}

QToolBar *toolbarAncestor(QWidget *widget) {
    for(QWidget *current=widget;current;current=current->parentWidget())
        if(auto *bar=qobject_cast<QToolBar *>(current)) return bar;
    return nullptr;
}

bool containsVolumePanel(QWidget *widget) {
    if(widget->inherits("MasterVolumeWidget")) return true;
    for(QWidget *child:widget->findChildren<QWidget *>())
        if(child->inherits("MasterVolumeWidget")) return true;
    return false;
}

bool isSmallPanel(QWidget *widget) {
    if(!widget->isWindow() || widget->property(DecorationProperty).toBool()) return false;
    if(widget->inherits("QComboBoxPrivateContainer")) return false;
    if(widget->width()<12 || widget->height()<12 || widget->width()>560 || widget->height()>600) return false;
    const auto type=widget->windowType();
    if(type==Qt::Popup) return true;
    return containsVolumePanel(widget) && widget->windowModality()==Qt::NonModal
        && (type==Qt::Dialog || type==Qt::Tool) && widget->windowFlags().testFlag(Qt::FramelessWindowHint);
}

class PopupDecoration final : public QObject {
public:
    PopupDecoration(QWidget *popup,QToolBar *bar)
        : QObject(popup),panel(popup),sourceBar(bar),originalStyle(popup->styleSheet()),
            originalStyledBackground(popup->testAttribute(Qt::WA_StyledBackground)) {
        setObjectName(QStringLiteral("maclightToolbarPopupDecoration"));
        popup->setProperty("maclightToolbarPopup",true);
        popup->setProperty("maclightToolbarPopupOriginalClass",QString::fromLatin1(popup->metaObject()->className()));
        popup->setAttribute(Qt::WA_StyledBackground,true);
        popup->setStyleSheet(originalStyle+resolveSurfaceThemeStyles(QString::fromUtf8(PopupStyle)));
        applyRoundedPopupSurface(popup,CornerRadius);
        refresh();
    }

    ~PopupDecoration() override { if(!QCoreApplication::closingDown()) restore(); }

    QToolBar *toolbar() const { return sourceBar; }

    void refresh() {
        QWidget *popup=panel;
        if(!popup) return;
        if(!popup->isWindow()) {
            restore();
            return;
        }
        if(!popup->property("maclightToolbarPopup").toBool()) {
            restored=false;
            popup->setProperty("maclightToolbarPopup",true);
            popup->setAttribute(Qt::WA_StyledBackground,true);
            popup->setStyleSheet(withoutPopupStyle(popup->styleSheet())+resolveSurfaceThemeStyles(QString::fromUtf8(PopupStyle)));
        }
        // 材质使用应用内底图；原面板仍是不透明圆角窗口，原音量控件不变。
        attachFrostedSurface(popup,FrostedRole::Panel,sourceBar ? sourceBar->window() : popup->parentWidget());
        applyRoundedPopupSurface(popup,CornerRadius);
    }

    void restore() {
        if(!panel || restored) return;
        restored=true;
        removeRoundedPopupSurface(panel);
        panel->setProperty("maclightToolbarPopup",false);
        panel->setStyleSheet(withoutPopupStyle(panel->styleSheet()));
        panel->setAttribute(Qt::WA_StyledBackground,originalStyledBackground);
    }

private:
    QPointer<QWidget> panel;
    QPointer<QToolBar> sourceBar;
    QString originalStyle;
    bool originalStyledBackground=false;
    bool restored=false;
};

class ToolbarPopupLayer final : public QObject {
public:
    explicit ToolbarPopupLayer(QObject *parent) : QObject(parent) {
        setObjectName(QStringLiteral("maclightToolbarPopupLayer"));
        qApp->installEventFilter(this);
    }
    ~ToolbarPopupLayer() override {
        if(qApp) qApp->removeEventFilter(this);
        if(!QCoreApplication::closingDown()) {
            const auto copy=decorations;decorations.clear();
            for(const auto &decoration:copy) if(decoration) { decoration->restore();delete decoration; }
        }
    }
    void inspectExisting() { for(QWidget *widget:QApplication::allWidgets()) inspect(widget); }
protected:
    bool eventFilter(QObject *watched,QEvent *event) override {
        auto *widget=qobject_cast<QWidget *>(watched);
        if(!widget || widget->property(DecorationProperty).toBool()) return false;
        if(event->type()==QEvent::MouseButtonPress || event->type()==QEvent::KeyPress) rememberToolbar(widget,event);
        if(event->type()==QEvent::Polish || event->type()==QEvent::Show) inspect(widget);
        auto decoration=decorations.value(widget);
        if(decoration) {
            // 原控件从内嵌状态回到弹层时，在首次显示前恢复窗口外形与无阴影提示。
            if(event->type()==QEvent::ParentChange) decoration->refresh();
            if(event->type()==QEvent::Move || event->type()==QEvent::Resize || event->type()==QEvent::Show
                || event->type()==QEvent::ParentChange || event->type()==QEvent::ScreenChangeInternal) queueRefresh(widget);
        }
        // 所有输入、动作、焦点与关闭事件均交回原控件。
        return false;
    }
private:
    QHash<QWidget *,QPointer<PopupDecoration>> decorations;
    QSet<QWidget *> creating;
    QPointer<QToolButton> recentButton;
    QPointer<QToolBar> recentBar;
    QElapsedTimer gestureAge;

    void inspect(QWidget *widget) {
        if(!widget || creating.contains(widget) || !isSmallPanel(widget)) return;
        if(QToolBar *bar=sourceFor(widget)) {
            if(!decorations.value(widget)) {
                creating.insert(widget);
                auto *decoration=new PopupDecoration(widget,bar);
                creating.remove(widget);decorations.insert(widget,decoration);
                connect(widget,&QObject::destroyed,this,[this,widget] { decorations.remove(widget);creating.remove(widget); });
                qApp->setProperty("maclightToolbarPopupStyledCount",qApp->property("maclightToolbarPopupStyledCount").toInt()+1);
            }
            queueRefresh(widget);
        }
    }

    void rememberToolbar(QWidget *widget,QEvent *event) {
        if(event->type()==QEvent::KeyPress) {
            const int key=static_cast<QKeyEvent *>(event)->key();
            if(key!=Qt::Key_Down && key!=Qt::Key_Space && key!=Qt::Key_Return && key!=Qt::Key_Enter) return;
        }
        for(QWidget *current=widget;current;current=current->parentWidget()) {
            auto *button=qobject_cast<QToolButton *>(current);
            if(!button) continue;
            QToolBar *bar=toolbarAncestor(button);
            if(bar && bar->isVisible() && button->isEnabled()) {
                recentButton=button; recentBar=bar; gestureAge.start();
            }
            return;
        }
    }

    QToolBar *sourceFor(QWidget *popup) {
        for(QWidget *parent=popup->parentWidget();parent;parent=parent->parentWidget()) {
            if(QToolBar *bar=toolbarAncestor(parent)) return bar;
            if(auto decoration=decorations.value(parent)) if(decoration->toolbar()) return decoration->toolbar();
        }
        if(auto *menu=qobject_cast<QMenu *>(popup)) {
            for(QWidget *top:QApplication::topLevelWidgets()) {
                auto *main=qobject_cast<QMainWindow *>(top);
                if(!main || !main->isVisible()) continue;
                for(QToolBar *bar:main->findChildren<QToolBar *>()) {
                    if(!bar->isVisible()) continue;
                    for(QToolButton *button:bar->findChildren<QToolButton *>())
                        if(button->menu()==menu || (button->defaultAction() && button->defaultAction()->menu()==menu)) return bar;
                }
            }
        }
        if(!recentButton || !recentBar || !gestureAge.isValid() || gestureAge.elapsed()>1500) return nullptr;
        if(!recentBar->isVisible() || !recentButton->isVisible()) return nullptr;
        QWidget *owner=popup->parentWidget();
        if(owner && owner->window()!=recentBar->window()) return nullptr;
        const QRect anchor(recentButton->mapToGlobal(QPoint()),recentButton->size());
        const QRect bounds(popup->mapToGlobal(QPoint()),popup->size());
        const bool nearVertical=qAbs(bounds.top()-anchor.bottom())<=64 || qAbs(bounds.bottom()-anchor.top())<=64;
        const bool nearHorizontal=bounds.right()>=anchor.left()-48 && bounds.left()<=anchor.right()+48;
        return nearVertical && nearHorizontal ? recentBar.data() : nullptr;
    }

    void queueRefresh(QWidget *popup) {
        const QPointer<QWidget> pending(popup);
        QMetaObject::invokeMethod(this,[this,pending] {
            if(pending) if(auto decoration=decorations.value(pending)) decoration->refresh();
        },Qt::QueuedConnection);
    }
};
}

bool installToolbarPopupLayer() {
    if(!qApp || QThread::currentThread()!=qApp->thread()) return false;
    if(qApp->findChild<QObject *>(QStringLiteral("maclightToolbarPopupLayer"),Qt::FindDirectChildrenOnly)) return true;
    auto *layer=new ToolbarPopupLayer(qApp);
    layer->inspectExisting();
    qApp->setProperty("maclightToolbarPopupLayerInstalled",true);
    return true;
}
