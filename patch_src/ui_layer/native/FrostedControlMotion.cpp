#include "FrostedControlMotion.h"
#include "FrostedMaterial.h"
#include "FrostedMotion.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QEvent>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QtMath>
#include <QtGui/QPainter>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QGraphicsEffect>
#include <QtWidgets/QWidget>
#include <memory>

namespace {
constexpr const char *Owned="maclightFrostedControlMotionOwned";
constexpr int DurationMs=100;
int samplingDepth=0;
bool guiThread() { return qApp && QThread::currentThread()==qApp->thread(); }

class ControlEffect final : public QGraphicsEffect {
public:
    explicit ControlEffect(QWidget *widget) : QGraphicsEffect(widget) {
        setObjectName(QStringLiteral("maclightFrostedControlMotionEffect"));setProperty(Owned,true);setEnabled(false);
    }
    void frames(const QImage &oldFrame,const QImage &newFrame) { before=oldFrame;after=newFrame; }
    void progress(qreal value) { amount=value;setEnabled(value<1);update(); }
    QImage frame() const { return frostedCrossfadeFrame(before,after,amount); }
protected:
    void draw(QPainter *painter) override {
        if(amount>=1 || after.isNull()) { drawSource(painter);return; }
        painter->drawImage(QPointF(),frame());
    }
private:
    QImage before,after;qreal amount=1;
};

struct State {
    QPointer<QWidget> widget;QPointer<ControlEffect> effect;QImage cached,pendingBefore;
    QVector<QMetaObject::Connection> connections;
    QElapsedTimer clock,snapshotClock;qulonglong captures=0;qreal progress=1;bool animating=false,transitionQueued=false,snapshotQueued=false;
};

class Controller final : public QObject {
public:
    Controller() : QObject(qApp) {
        setObjectName(QStringLiteral("maclightFrostedControlMotion"));qApp->installEventFilter(this);
        timer=new QTimer(this);timer->setInterval(16);connect(timer,&QTimer::timeout,this,[this] { tick(); });
        connect(qApp,&QCoreApplication::aboutToQuit,this,[this] { shutdown(); });
    }
    ~Controller() override { shutdown(); }
    bool attach(QWidget *widget) {
        if(stopping || !widget || widget->isWindow() || (!qobject_cast<QAbstractButton *>(widget) && !qobject_cast<QComboBox *>(widget))) return false;
        if(states.contains(widget)) return states.value(widget)->effect && widget->graphicsEffect()==states.value(widget)->effect;
        if(widget->graphicsEffect()) { widget->setProperty("maclightFrostedControlMotionState",QStringLiteral("original-effect-preserved"));return false; }
        auto state=std::make_shared<State>();state->widget=widget;state->effect=new ControlEffect(widget);widget->setGraphicsEffect(state->effect);states.insert(widget,state);
        state->connections.append(connect(widget,&QObject::destroyed,this,[this,widget] { states.remove(widget); }));
        if(auto *button=qobject_cast<QAbstractButton *>(widget)) state->connections.append(connect(button,&QAbstractButton::toggled,this,[this,state] { observe(state); }));
        if(auto *combo=qobject_cast<QComboBox *>(widget)) state->connections.append(connect(combo,QOverload<int>::of(&QComboBox::currentIndexChanged),this,[this,state] { observe(state); }));
        widget->setProperty("maclightFrostedControlMotionState",QStringLiteral("settled"));widget->setProperty("maclightFrostedControlMotionProgress",1.0);queueSnapshot(state);return true;
    }
    void detach(QWidget *widget) {
        const auto state=states.take(widget);if(!state) return;
        for(const auto &connection:state->connections) disconnect(connection);state->connections.clear();
        state->animating=false;
        if(state->widget && state->effect && state->widget->graphicsEffect()==state->effect) state->widget->setGraphicsEffect(nullptr);
        if(state->widget) { state->widget->setProperty("maclightFrostedControlMotionState",QVariant());state->widget->setProperty("maclightFrostedControlMotionProgress",QVariant()); }
    }
    void shutdown() {
        if(stopping) return;stopping=true;timer->stop();if(qApp) qApp->removeEventFilter(this);
        const auto keys=states.keys();for(QWidget *widget:keys) detach(widget);states.clear();
    }
protected:
    bool eventFilter(QObject *object,QEvent *event) override {
        if(stopping || samplingDepth || frostedSamplingActive() || frostedMotionSamplingActive()) return false;
        auto *widget=qobject_cast<QWidget *>(object);const auto state=states.value(widget);if(!state) return false;
        switch(event->type()) {
        case QEvent::Enter:case QEvent::Leave:case QEvent::HoverEnter:case QEvent::HoverLeave:case QEvent::HoverMove:
        case QEvent::MouseButtonPress:case QEvent::MouseButtonRelease:case QEvent::KeyPress:case QEvent::KeyRelease:
        case QEvent::FocusIn:case QEvent::FocusOut:case QEvent::EnabledChange:
            observe(state);break;
        case QEvent::Paint:queueSnapshot(state);break;
        case QEvent::PaletteChange:
            // 背板纹理更新不应清空正在播放的悬停帧；仅在实际前景变化时接续过渡。
            observe(state);break;
        case QEvent::Resize:case QEvent::ScreenChangeInternal:case QEvent::StyleChange:case QEvent::FontChange:
        case QEvent::Show:case QEvent::Hide:
            state->animating=false;state->progress=1;state->cached=QImage();if(state->effect) state->effect->progress(1);
            widget->setProperty("maclightFrostedControlMotionState",event->type()==QEvent::Hide ? QStringLiteral("hidden") : QStringLiteral("settled"));
            widget->setProperty("maclightFrostedControlMotionProgress",1.0);queueSnapshot(state);break;
        default:break;
        }
        return false;
    }
private:
    QHash<QWidget *,std::shared_ptr<State>> states;QTimer *timer=nullptr;bool stopping=false;
    bool owns(const std::shared_ptr<State> &state) const { return state->widget && state->effect && state->widget->graphicsEffect()==state->effect && states.value(state->widget)==state; }
    QImage capture(const std::shared_ptr<State> &state) {
        if(!owns(state) || !state->widget->isVisible() || state->widget->window()->isMinimized()) return {};
        QScopedValueRollback<int> guard(samplingDepth,samplingDepth+1);QWidget *widget=state->widget;state->effect->setEnabled(false);
        const qreal dpr=widget->devicePixelRatioF();const QSize pixels(qMax(1,qRound(widget->width()*dpr)),qMax(1,qRound(widget->height()*dpr)));
        if(pixels.width()>8192 || pixels.height()>8192 || qint64(pixels.width())*pixels.height()>8*1024*1024) return {};
        QImage image(pixels,QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(dpr);image.fill(Qt::transparent);
        // 不强制铺根窗口背景，透明复选框等控件仍露出原父级材质，不生成矩形底块。
        { QPainter painter(&image);widget->render(&painter,QPoint(),QRegion(),QWidget::DrawChildren); }
        state->snapshotClock.start();
        widget->setProperty("maclightFrostedControlCaptureCount",QVariant::fromValue<qulonglong>(++state->captures));
        return image;
    }
    void queueSnapshot(const std::shared_ptr<State> &state) {
        if(stopping || state->snapshotQueued || state->transitionQueued || state->animating || !owns(state)) return;
        const int delay=state->snapshotClock.isValid() ? qMax(0,100-int(qMin<qint64>(100,state->snapshotClock.elapsed()))) : 0;
        state->snapshotQueued=true;QTimer::singleShot(delay,this,[this,state] {
            state->snapshotQueued=false;if(stopping || state->animating || state->transitionQueued || !owns(state)) return;
            state->cached=capture(state);
        });
    }
    void observe(const std::shared_ptr<State> &state) {
        if(stopping || samplingDepth || frostedSamplingActive() || frostedMotionSamplingActive() || !owns(state) || state->transitionQueued) return;
        state->pendingBefore=state->animating ? state->effect->frame() : state->cached;state->transitionQueued=true;
        QTimer::singleShot(0,this,[this,state] {
            state->transitionQueued=false;if(stopping || !owns(state)) return;
            const QImage next=capture(state);if(next.isNull()) { state->animating=false;state->progress=1;state->effect->progress(1);state->widget->setProperty("maclightFrostedControlMotionState",QStringLiteral("settled"));state->widget->setProperty("maclightFrostedControlMotionProgress",1.0);return; }
            if(state->animating && next==state->cached) { state->effect->progress(state->progress);return; }
            const QImage before=state->pendingBefore;state->cached=next;
            if(before.isNull() || before.size()!=next.size() || !qFuzzyCompare(before.devicePixelRatioF(),next.devicePixelRatioF()) || before==next) {
                state->animating=false;state->progress=1;state->effect->progress(1);
                state->widget->setProperty("maclightFrostedControlMotionState",QStringLiteral("settled"));state->widget->setProperty("maclightFrostedControlMotionProgress",1.0);return;
            }
            state->progress=0;state->animating=true;state->clock.start();state->effect->frames(before,next);state->effect->progress(0);
            state->widget->setProperty("maclightFrostedControlMotionState",QStringLiteral("blending"));state->widget->setProperty("maclightFrostedControlMotionProgress",0.0);timer->start();
        });
    }
    void tick() {
        bool active=false;
        for(const auto &state:states) if(state->animating) {
            if(!owns(state)) { state->animating=false;continue; }
            state->progress=frostedMotionEasedProgress(qreal(state->clock.elapsed())/DurationMs);state->effect->progress(state->progress);
            state->widget->setProperty("maclightFrostedControlMotionProgress",state->progress);
            if(state->progress>=1) { state->animating=false;state->widget->setProperty("maclightFrostedControlMotionState",QStringLiteral("settled"));queueSnapshot(state); }
            else active=true;
        }
        if(!active) timer->stop();
    }
};
QPointer<Controller> controller;
}

QImage frostedCrossfadeFrame(const QImage &before,const QImage &after,qreal progress) {
    if(after.isNull()) return before;
    if(before.isNull() || before.size()!=after.size() || progress>=1) return after;
    if(progress<=0) return before;
    const QImage oldImage=before.convertToFormat(QImage::Format_ARGB32_Premultiplied),newImage=after.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage image(after.size(),QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(after.devicePixelRatioF());
    const int amount=qBound(0,qRound(progress*255),255),inverse=255-amount;
    // 在预乘通道上作 Plus 加权并只取整一次；不走 SourceOver，不把相同文字冲淡。
    const auto mix=[amount,inverse](int oldValue,int newValue) { return (oldValue*inverse+newValue*amount+127)/255; };
    for(int y=0;y<image.height();++y) {
        const auto *oldLine=reinterpret_cast<const QRgb *>(oldImage.constScanLine(y));const auto *newLine=reinterpret_cast<const QRgb *>(newImage.constScanLine(y));auto *line=reinterpret_cast<QRgb *>(image.scanLine(y));
        for(int x=0;x<image.width();++x) line[x]=qRgba(mix(qRed(oldLine[x]),qRed(newLine[x])),mix(qGreen(oldLine[x]),qGreen(newLine[x])),mix(qBlue(oldLine[x]),qBlue(newLine[x])),mix(qAlpha(oldLine[x]),qAlpha(newLine[x])));
    }
    return image;
}
bool installFrostedControlMotion(QWidget *control) {
    if(!guiThread() || QCoreApplication::closingDown()) return false;
    if(!controller) controller=new Controller;return controller->attach(control);
}
void removeFrostedControlMotion(QWidget *control) {
    if(!guiThread() || !controller) return;
    if(control) controller->detach(control);else delete controller;
}
bool frostedControlMotionSamplingActive() { return samplingDepth>0; }
