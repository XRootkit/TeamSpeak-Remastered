#include "ReadableText.h"
#include "ThemeEngine.h"

#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QTimer>
#include <QtGui/QTextBlock>
#include <QtGui/QTextCursor>
#include <QtGui/QTextDocument>
#include <QtWidgets/QTextEdit>
#include <cmath>

namespace {
const char *const GuardName = "maclightReadableTextGuard";

qreal channel(qreal value) { return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4); }
qreal luminance(const QColor &color) {
    return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF()) + 0.0722 * channel(color.blueF());
}
// WCAG 对比度
qreal contrast(const QColor &a, const QColor &b) {
    const qreal x = luminance(a), y = luminance(b);
    return (qMax(x, y) + 0.05) / (qMin(x, y) + 0.05);
}

class Guard final : public QObject {
public:
    explicit Guard(QTextEdit *edit) : QObject(edit), view(edit) {
        setObjectName(QLatin1String(GuardName));
        watchTheme(this, [this] { pendingFrom = 0; pendingTo = -1; schedule(); });
        attach();
    }
    void attach() {
        if (!view || document == view->document()) return;
        QObject::disconnect(changed);
        document = view->document();
        changed = connect(document, &QTextDocument::contentsChange, this, [this](int position, int, int added) {
            if (busy) return;
            pendingFrom = pendingFrom < 0 ? position : qMin(pendingFrom, position);
            pendingTo = pendingTo < 0 ? position + added : qMax(pendingTo, position + added);
            schedule();
        });
        pendingFrom = 0; pendingTo = -1;
        schedule();
    }
private:
    QPointer<QTextEdit> view;
    QPointer<QTextDocument> document;
    QMetaObject::Connection changed;
    bool busy = false, queued = false;
    int pendingFrom = -1, pendingTo = -1;   // pendingTo = -1 表示到文末
    void schedule() {
        if (queued) return;
        queued = true;
        QTimer::singleShot(0, this, [this] { queued = false; process(); });
    }
    QColor background() const {
        const ThemeColors &theme = themeColors();
        if (view && view->objectName() == QLatin1String("InfoFrame")) return theme.inspector;
        return theme.center;
    }
    void process() {
        if (!view) return;
        if (document != view->document()) { attach(); return; }
        if (!document || pendingFrom < 0) return;
        const int from = qMax(0, pendingFrom);
        const int to = pendingTo < 0 ? document->characterCount() : qMin(pendingTo, document->characterCount());
        pendingFrom = -1; pendingTo = -1;
        const ThemeColors &theme = themeColors();
        const QColor base = background();
        QScopedValueRollback<bool> guard(busy, true);
        QTextCursor editor(document);
        bool editing = false;
        for (QTextBlock block = document->findBlock(from); block.isValid() && block.position() <= to; block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const QTextFragment fragment = it.fragment();
                if (!fragment.isValid()) continue;
                const QTextCharFormat format = fragment.charFormat();
                if (format.isImageFormat() || !format.hasProperty(QTextFormat::ForegroundBrush)) continue;
                const QColor color = format.foreground().color();
                if (!color.isValid() || color.alpha() == 0) continue;
                if (contrast(color, base) >= 3.0) continue;
                // 链接改用强调色，其余改用次要文字色；两者在深浅主题下都满足可读对比
                QColor replacement = format.isAnchor() ? theme.accent : theme.muted;
                if (contrast(replacement, base) < 3.0) replacement = theme.text2;
                QTextCharFormat patch;
                patch.setForeground(replacement);
                if (!editing) { editor.beginEditBlock(); editing = true; }
                editor.setPosition(fragment.position());
                editor.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
                editor.mergeCharFormat(patch);
            }
        }
        if (editing) editor.endEditBlock();
    }
};
}

void installReadableText(QTextEdit *edit) {
    if (!edit) return;
    for (QObject *child : edit->children())
        if (child->objectName() == QLatin1String(GuardName)) { static_cast<Guard *>(child)->attach(); return; }
    new Guard(edit);
}
