#include "ConversationActions.h"
#include "ThemeEngine.h"
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtGui/QInputMethod>
#include <QtGui/QInputMethodEvent>
#include <QtGui/QPainter>
#include <QtGui/QTextDocument>
#include <QtWidgets/QApplication>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QTextEdit>
#include <QtWidgets/QPushButton>

namespace {
class AccentSendButton final : public QPushButton {
public:
    explicit AccentSendButton(QWidget *parent) : QPushButton(parent) {
        setAttribute(Qt::WA_NoSystemBackground);
    }
protected:
    void paintEvent(QPaintEvent *) override {
        // 只重绘新增按钮的外观，点击、按压、可访问名称与信号仍由原生按钮处理；颜色随主题与强调色变化。
        const ThemeColors &theme = themeColors();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor fill = !isEnabled() ? theme.surface2
            : isDown() ? theme.accentPressed : underMouse() ? theme.accentHover : theme.accent;
        painter.setPen(Qt::NoPen);
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 7, 7);
        painter.setFont(font());
        painter.setPen(isEnabled() ? theme.accentText : theme.faint);
        painter.drawText(rect(), Qt::AlignCenter, text());
    }
};

class OriginalComposer final : public QObject {
public:
    explicit OriginalComposer(QTextEdit *source) : QObject(source), edit(source) {
        setObjectName(QStringLiteral("UnifiedOriginalComposer"));
        send = new AccentSendButton(source->parentWidget());
        send->setObjectName(QStringLiteral("UnifiedSendMessage"));
        send->setText(QStringLiteral("发送"));
        send->setToolTip(QStringLiteral("发送消息"));
        send->setFocusPolicy(Qt::NoFocus);
        send->setAutoDefault(false);
        send->setDefault(false);
        send->setStyleSheet(QStringLiteral("QPushButton { background:transparent; border:none; border-radius:7px; padding:0px 8px; min-height:0px; }"));
        source->installEventFilter(this);
        ensureTextInset();
        connect(source, &QObject::destroyed, send, &QObject::deleteLater);
        connect(send, &QPushButton::clicked, this, [this] {
            if (!canSend()) return;
            const QPointer<OriginalComposer> guarded(this);
            const QPointer<QTextEdit> target = edit;
            if (auto *input = qApp->inputMethod()) input->commit();
            // 输入法提交可同步关闭聊天页；提交完成后重新核对对象和真实文本。
            if (guarded && target && guarded->canSend() && !target->toPlainText().trimmed().isEmpty())
                QMetaObject::invokeMethod(target, "returnPressed", Qt::DirectConnection);
        });
        rebind();
        synchronize();
    }
    void rebind() {
        if (!edit || document == edit->document()) return;
        QObject::disconnect(changed);
        document = edit->document();
        changed = connect(document, &QTextDocument::contentsChanged, this, [this] { synchronize(); });
        synchronize();
    }
protected:
    bool eventFilter(QObject *, QEvent *event) override {
        const QPointer<OriginalComposer> guarded(this);
        rebind();
        if (!guarded) return true;
        if (event->type() == QEvent::InputMethod) {
            preeditActive = !static_cast<QInputMethodEvent *>(event)->preeditString().isEmpty();
            synchronize();
            if (!guarded) return true;
        }
        if (event->type() == QEvent::StyleChange) ensureTextInset();
        if (!guarded) return true;
        if (event->type() == QEvent::Resize) ensureTextInset();
        if (!guarded) return true;
        switch (event->type()) {
        case QEvent::Resize: case QEvent::Move: case QEvent::Show: case QEvent::Hide:
        case QEvent::EnabledChange: case QEvent::ReadOnlyChange: case QEvent::ParentChange: case QEvent::DynamicPropertyChange:
            synchronize(); break;
        default: break;
        }
        return false;
    }
private:
    QPointer<QTextEdit> edit;
    QPointer<QTextDocument> document;
    QPointer<QPushButton> send;
    QMetaObject::Connection changed;
    bool preeditActive = false, settingInset = false;
    void ensureTextInset() {
        if (!edit || settingInset) return;
        const QString begin = QStringLiteral("/* unified-send-inset */");
        const QString end = QStringLiteral("/* unified-send-inset-end */");
        const QString existing = edit->styleSheet();
        QString base = existing;
        const int first = base.indexOf(begin);
        if (first >= 0) {
            const int last = base.indexOf(end, first);
            if (last >= 0) base.remove(first, last + end.size() - first);
        }
        base = base.trimmed();
        // 过窄时收起新增按钮，让原编辑器保留可用宽度与原回车发送方式。
        const int inset = edit->width() >= 220 ? 86 : 6;
        const QString styled = base + QStringLiteral("\n/* unified-send-inset */\nQTextEdit#ChatLineEdit { padding-right: %1px; }\n/* unified-send-inset-end */").arg(inset);
        if (existing == styled) return;
        settingInset = true;
        const QPointer<OriginalComposer> guarded(this);
        edit->setStyleSheet(styled);
        if (guarded) settingInset = false;
    }
    bool canSend() const {
        return edit && edit->width() >= 220 && edit->isEnabled() && !edit->isReadOnly()
            && !edit->property("helpTextVisible").toBool()
            && (preeditActive || !edit->toPlainText().trimmed().isEmpty());
    }
    void synchronize() {
        if (!edit || !send || !edit->parentWidget()) return;
        const QPointer<OriginalComposer> guarded(this);
        const QPointer<QTextEdit> target = edit;
        const QPointer<QPushButton> button = send;
        // 只移动新增按钮，不给原编辑器更换父对象，原焦点链与布局继续生效。
        if (button->parentWidget() != target->parentWidget()) button->setParent(target->parentWidget());
        if (!guarded || !target || !button) return;
        const int height = qBound(20, target->height() - 4, 32);
        button->setGeometry(target->x() + qMax(0, target->width() - 76),
            target->y() + qMax(0, (target->height() - height) / 2), 66, height);
        if (!guarded || !target || !button) return;
        button->setEnabled(guarded->canSend());
        if (!guarded || !target || !button) return;
        button->setVisible(target->isVisible() && target->width() >= 220);
        if (!guarded || !target || !button) return;
        button->raise();
    }
};
}

void prepareConversationActions(QMainWindow *window) {
    if (!window) return;
    for (QTextEdit *edit : window->findChildren<QTextEdit *>(QStringLiteral("ChatLineEdit"))) {
        if (edit->metaObject()->indexOfSignal("returnPressed()") < 0) continue;
        if (auto *existing = dynamic_cast<OriginalComposer *>(edit->findChild<QObject *>(QStringLiteral("UnifiedOriginalComposer"), Qt::FindDirectChildrenOnly))) {
            existing->rebind();
        } else new OriginalComposer(edit);
    }
}
