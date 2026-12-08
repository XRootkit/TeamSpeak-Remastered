#include "FrostedCaret.h"
#include <QtCore/QEvent>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtGui/QPainter>
#include <QtGui/QTextCursor>
#include <QtGui/QInputMethodEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QTextEdit>

namespace {
class CaretPixel final : public QWidget {
public:
    CaretPixel(QWidget *parent,const QColor &ink) : QWidget(parent),color(ink) {
        setObjectName(QStringLiteral("MacLightFrostedChatCaret"));setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_NoSystemBackground);
        setStyleSheet(QStringLiteral("background:transparent;border:none;"));hide();
    }
protected:
    void paintEvent(QPaintEvent *) override { QPainter painter(this);painter.fillRect(rect(),color); }
private:
    QColor color;
};

class CaretLayer final : public QObject {
public:
    CaretLayer(QTextEdit *editor,const QColor &ink) : QObject(editor),edit(editor),originalWidth(editor->cursorWidth()) {
        pixel=new CaretPixel(editor->viewport(),ink);editor->setCursorWidth(0);
        editor->installEventFilter(this);editor->viewport()->installEventFilter(this);
        connect(editor,&QTextEdit::cursorPositionChanged,this,[this] { reset(); });
        connect(editor,&QTextEdit::selectionChanged,this,[this] { reset(); });
        connect(editor->verticalScrollBar(),&QScrollBar::valueChanged,this,[this] { refresh(); });
        connect(editor->horizontalScrollBar(),&QScrollBar::valueChanged,this,[this] { refresh(); });
        connect(&timer,&QTimer::timeout,this,[this] { visiblePhase=!visiblePhase;refresh(); });
        connect(qApp,&QCoreApplication::aboutToQuit,this,[this] { restore(); });reset();
    }
    ~CaretLayer() override { restore();if(pixel) delete pixel; }
protected:
    bool eventFilter(QObject *,QEvent *event) override {
        switch(event->type()) {
        case QEvent::InputMethod: {
            auto *input=static_cast<QInputMethodEvent *>(event);imeCursor=true;
            for(const auto &attribute:input->attributes()) if(attribute.type==QInputMethodEvent::Cursor) imeCursor=attribute.length!=0;
            if(input->preeditString().isEmpty()) imeCursor=true;
            reset();break;
        }
        case QEvent::FocusIn:case QEvent::KeyPress:case QEvent::MouseButtonPress:reset();break;
        case QEvent::FocusOut:case QEvent::Hide:if(pixel) pixel->hide();break;
        case QEvent::Resize:case QEvent::Show:case QEvent::Wheel:refresh();break;
        default:break;
        }
        return false;
    }
private:
    QPointer<QTextEdit> edit;QPointer<CaretPixel> pixel;QTimer timer;
    int originalWidth=1;bool visiblePhase=true,restored=false,imeCursor=true;
    void reset() {
        if(restored) return;visiblePhase=true;
        const int interval=QApplication::cursorFlashTime();
        if(interval>0) timer.start(qMax(1,interval/2));else timer.stop();refresh();
        QTimer::singleShot(0,this,[this] { refresh(); });
    }
    void refresh() {
        if(restored || !edit || !pixel) return;
        const bool show=visiblePhase && imeCursor && edit->isVisible() && edit->hasFocus() && edit->window()->isActiveWindow() && edit->isEnabled()
            && !edit->isReadOnly() && !edit->textCursor().hasSelection() && !QApplication::activePopupWidget();
        if(!show) { pixel->hide();return; }
        QRect rectangle=edit->cursorRect();rectangle.setWidth(qMax(1,originalWidth));
        rectangle=rectangle.intersected(edit->viewport()->rect());
        if(rectangle.isEmpty()) { pixel->hide();return; }
        pixel->setGeometry(rectangle);pixel->raise();pixel->show();
    }
    void restore() {
        if(restored) return;restored=true;timer.stop();if(pixel) pixel->hide();
        if(edit) {
            if(edit->cursorWidth()==0) edit->setCursorWidth(originalWidth);
            edit->setProperty("maclightFrostedCaretInstalled",false);
        }
    }
};
}

void installFrostedChatCaret(QTextEdit *editor,const QColor &color) {
    if(!editor || !qApp || editor->property("maclightFrostedCaretInstalled").toBool() || editor->cursorWidth()<1) return;
    new CaretLayer(editor,color);editor->setProperty("maclightFrostedCaretInstalled",true);
}
