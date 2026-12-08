#include "CompactProfileAppearance.h"

#include <QtCore/QEvent>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonDocument>
#include <QtCore/QFile>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QAbstractTextDocumentLayout>
#include <QtGui/QImage>
#include <QtGui/QPixmap>
#include <QtGui/QTextBlock>
#include <QtGui/QTextCursor>
#include <QtGui/QTextDocument>
#include <QtGui/QTextDocumentFragment>
#include <QtGui/QTextImageFormat>
#include <QtGui/QTextTable>
#include <QtWidgets/QApplication>
#include <QtWidgets/QTextEdit>
#include <algorithm>
#include <cmath>

namespace {
constexpr int CompactPairsProperty = QTextFormat::UserProperty + 0x4c30;
const char *ObserverName = "maclightCompactProfileObserver";

bool enabled(QTextEdit *view) {
    return view && view->objectName() == QStringLiteral("InfoFrame")
        && view->property("maclightProfileChatLayout").toBool();
}

bool avatar(const QTextImageFormat &format) {
    const QUrl address(format.name());
    return address.scheme().contains(QStringLiteral("avatar"), Qt::CaseInsensitive)
        || address.fileName().startsWith(QStringLiteral("avatar_"), Qt::CaseInsensitive);
}

QTextImageFormat scaledAvatar(QTextDocument *document, int position, QTextImageFormat format) {
    QSizeF size(format.width(), format.height());
    if (size.width() <= 0 || size.height() <= 0) {
        const QVariant resource = document->resource(QTextDocument::ImageResource, QUrl(format.name()));
        if (resource.canConvert<QImage>()) size = qvariant_cast<QImage>(resource).size();
        else if (resource.canConvert<QPixmap>()) size = qvariant_cast<QPixmap>(resource).size();
        if (size.width() <= 0 || size.height() <= 0) {
            if (auto *handler = document->documentLayout()->handlerForObject(format.objectType()))
                size = handler->intrinsicSize(document, position, format);
        }
    }
    if (std::isfinite(size.width()) && std::isfinite(size.height()) && size.width() > 0 && size.height() > 0) {
        format.setWidth(40 * size.width() / size.height());
        format.setHeight(40);
    }
    return format;
}

QSizeF imageSize(QTextDocument *document, int position, const QTextImageFormat &format) {
    QSizeF size(format.width(), format.height());
    if (size.width() > 0 && size.height() > 0) return size;
    const QVariant resource = document->resource(QTextDocument::ImageResource, QUrl(format.name()));
    if (resource.canConvert<QImage>()) return qvariant_cast<QImage>(resource).size();
    if (resource.canConvert<QPixmap>()) return qvariant_cast<QPixmap>(resource).size();
    if (auto *handler = document->documentLayout()->handlerForObject(format.objectType())) return handler->intrinsicSize(document, position, format);
    return QSizeF();
}

// B 方案资料栏顶部已有圆形头像：移除资料文本中首张表格之前的头像大图（小于 48 像素的国旗、徽章等保留）
bool removeInspectorAvatar(QTextDocument *document) {
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        if (QTextCursor(block).currentTable()) break;
        for (auto item = block.begin(); !item.atEnd(); ++item) {
            const QTextFragment fragment = item.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) continue;
            const QTextImageFormat image = fragment.charFormat().toImageFormat();
            const QSizeF size = imageSize(document, fragment.position(), image);
            if (!avatar(image) && !(size.width() >= 48 && size.height() >= 48)) continue;
            QTextCursor cursor(document);
            cursor.setPosition(fragment.position());
            cursor.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
            cursor.removeSelectedText();
            return true;
        }
    }
    return false;
}

// 自己的资料里，主程序显示的是旧的展示版本“3.6.7 [Stable] Windows”（Codex 时期按要求改的显示文字）；
// 这里同步换成当前补丁版本（读取 skin-version.json 的 clientVersion）。只改本机显示，服务器和他人看到的真实版本仍是 3.6.2。
bool syncClientVersion(QTextDocument *document) {
    static const QString display = [] {
        QFile file(QStringLiteral(":/maclight/skin-version.json"));
        if (!file.open(QIODevice::ReadOnly)) return QString();
        return QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("clientVersion")).toString();
    }();
    static const QString legacy = QStringLiteral("3.6.7 [Stable] Windows");
    if (display.isEmpty() || display == legacy) return false;
    QTextCursor found = document->find(legacy);
    if (found.isNull()) return false;
    found.insertText(display, found.charFormat());
    return true;
}

// 用户资料的标题是 client:// 链接；频道、服务器资料不做状态与大图的重排
bool clientInfo(QTextDocument *document) {
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        if (QTextCursor(block).currentTable()) return false;
        for (auto item = block.begin(); !item.atEnd(); ++item)
            if (item.fragment().charFormat().anchorHref().startsWith(QStringLiteral("client://"), Qt::CaseInsensitive)) return true;
    }
    return false;
}

// 单元格中第一张图片（没有则返回空格式）
QTextImageFormat firstImage(const QTextTableCell &cell) {
    for (QTextFrame::iterator it = cell.begin(); !it.atEnd(); ++it) {
        const QTextBlock block = it.currentBlock();
        if (!block.isValid()) continue;
        for (auto item = block.begin(); !item.atEnd(); ++item) {
            const QTextFragment fragment = item.fragment();
            if (fragment.isValid() && fragment.charFormat().isImageFormat()) return fragment.charFormat().toImageFormat();
        }
    }
    return QTextImageFormat();
}
QString cellText(const QTextTableCell &cell) {
    QStringList lines;
    for (QTextFrame::iterator it = cell.begin(); !it.atEnd(); ++it) {
        QString text = it.currentBlock().text();
        text.remove(QChar::ObjectReplacementCharacter);
        if (!text.trimmed().isEmpty()) lines << text.trimmed();
    }
    return lines.join(QLatin1Char(' '));
}
// 原资料末尾的状态表：两列，每行左侧是 iconpath: 状态图标（离开、静音、麦克风静音等），右侧是说明文字
bool statusTable(QTextTable *table) {
    if (!table || table->columns() != 2 || table->rows() < 1) return false;
    for (int row = 0; row < table->rows(); ++row) {
        const QTextImageFormat image = firstImage(table->cellAt(row, 0));
        if (!image.isValid() || !image.name().startsWith(QStringLiteral("iconpath:"), Qt::CaseInsensitive)) return false;
    }
    return true;
}

// 3.7.4：资料栏中把末尾的状态（离开、静音、麦克风静音）移到首个信息表（客户端版本、在线时间）下方，
// 图标缩到 16 像素、行距收紧；“离开 (理由)”改为“离开：理由”。只移动已有内容，不改变原文字和图标来源。
bool arrangeInspectorStatus(QTextDocument *document) {
    auto tables = document->findChildren<QTextTable *>();
    std::sort(tables.begin(), tables.end(), [](QTextTable *left, QTextTable *right) { return left->firstPosition() < right->firstPosition(); });
    QTextTable *info = nullptr, *status = nullptr;
    for (QTextTable *table : tables) {
        if (statusTable(table)) { if (info) status = table; continue; }
        if (!info && table->columns() == 2) info = table;
    }
    if (!info || !status || status->firstPosition() < info->lastPosition()) return false;
    struct Entry { QTextImageFormat image; QString text; };
    QList<Entry> entries;
    static const QRegularExpression awayReason(QStringLiteral("^离开\\s*[(（](.*)[)）]\\s*$"));
    for (int row = 0; row < status->rows(); ++row) {
        Entry entry{firstImage(status->cellAt(row, 0)), cellText(status->cellAt(row, 1))};
        const QRegularExpressionMatch match = awayReason.match(entry.text);
        if (match.hasMatch()) entry.text = QStringLiteral("离开：") + match.captured(1).trimmed();
        // 原客户端按图片名中的 size= 参数绘制状态图标，只改宽高不会变小；名字里的尺寸同步改为 16
        static const QRegularExpression sizeParameter(QStringLiteral("size=\\d+x\\d+"));
        QString imageName = entry.image.name(); imageName.replace(sizeParameter, QStringLiteral("size=16x16"));
        entry.image.setName(imageName);
        entry.image.setWidth(16); entry.image.setHeight(16);
        entry.image.setVerticalAlignment(QTextCharFormat::AlignMiddle);
        entries << entry;
    }
    QTextCursor cursor(document);
    cursor.beginEditBlock();
    // 先删掉末尾的状态表，再在信息表之后逐行插入紧凑的状态行
    cursor.setPosition(status->firstPosition() - 1);
    cursor.setPosition(status->lastPosition() + 1, QTextCursor::KeepAnchor);
    cursor.removeSelectedText();
    cursor.setPosition(info->lastPosition() + 1);
    QTextBlockFormat line;
    line.setTopMargin(1); line.setBottomMargin(1); line.setLeftMargin(2);
    QTextCharFormat text = cursor.charFormat();
    text.setVerticalAlignment(QTextCharFormat::AlignMiddle);
    for (const Entry &entry : entries) {
        cursor.insertBlock(line, text);
        cursor.insertImage(entry.image);
        cursor.insertText(QStringLiteral("  ") + entry.text, text);
    }
    cursor.endEditBlock();
    return true;
}

// 资料栏中的大图（头像等，48 像素以上，且不是状态图标）始终放在最下面
bool sinkLargeImages(QTextDocument *document) {
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        if (QTextCursor(block).currentTable()) continue;
        for (auto item = block.begin(); !item.atEnd(); ++item) {
            const QTextFragment fragment = item.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) continue;
            const QTextImageFormat image = fragment.charFormat().toImageFormat();
            if (image.name().startsWith(QStringLiteral("iconpath:"), Qt::CaseInsensitive)) continue;
            const QSizeF size = imageSize(document, fragment.position(), image);
            if (size.width() < 48 || size.height() < 48) continue;
            // 后面还有可见内容才需要下移
            bool contentAfter = false;
            QTextCursor probe(document); probe.setPosition(fragment.position() + fragment.length());
            probe.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
            QString rest = probe.selectedText(); rest.remove(QChar::ObjectReplacementCharacter); rest.remove(QChar::ParagraphSeparator);
            contentAfter = !rest.trimmed().isEmpty();
            if (!contentAfter) for (QTextBlock next = block.next(); next.isValid() && !contentAfter; next = next.next())
                for (auto part = next.begin(); !part.atEnd(); ++part) if (part.fragment().charFormat().isImageFormat()) { contentAfter = true; break; }
            if (!contentAfter) continue;
            QTextCursor cursor(document);
            cursor.beginEditBlock();
            cursor.setPosition(fragment.position());
            cursor.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
            cursor.removeSelectedText();
            cursor.movePosition(QTextCursor::End);
            cursor.insertBlock();
            cursor.insertImage(image);
            cursor.endEditBlock();
            return true;
        }
    }
    return false;
}

void compactAvatar(QTextDocument *document) {
    QTextBlock title;
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        QTextCursor cursor(block);
        // 标题只取首张表之前的原文段，不把表格字段或表后的说明当成标题。
        if (cursor.currentTable()) break;
        QString text = block.text();
        text.remove(QChar::ObjectReplacementCharacter);
        if (!text.trimmed().isEmpty()) { title = block; break; }
    }
    if (!title.isValid()) return;
    for (auto item = title.begin(); !item.atEnd(); ++item) {
        const QTextFragment fragment = item.fragment();
        if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) continue;
        const QTextImageFormat source = fragment.charFormat().toImageFormat();
        if (!avatar(source)) continue;
        const QTextImageFormat scaled = scaledAvatar(document, fragment.position(), source);
        if (scaled != source) {
            QTextCursor cursor(document);
            cursor.setPosition(fragment.position());
            cursor.setPosition(fragment.position() + 1, QTextCursor::KeepAnchor);
            cursor.setCharFormat(scaled);
        }
        return;
    }
    for (QTextBlock block = title.next(); block.isValid(); block = block.next()) {
        if (QTextCursor(block).currentTable()) continue;
        for (auto item = block.begin(); !item.atEnd(); ++item) {
            const QTextFragment fragment = item.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) continue;
            const QTextImageFormat source = fragment.charFormat().toImageFormat();
            if (!avatar(source)) continue;
            const QTextImageFormat scaled = scaledAvatar(document, fragment.position(), source);
            QTextCursor destination(title);
            destination.movePosition(QTextCursor::StartOfBlock);
            QTextCursor original(document);
            original.setPosition(fragment.position());
            original.setPosition(fragment.position() + 1, QTextCursor::KeepAnchor);
            // 仅移动原图片字符，完整保留其图片格式、原地址和锚点；不重建任何业务文字。
            original.removeSelectedText();
            destination.insertImage(scaled);
            destination.insertText(QStringLiteral("  "), QTextCharFormat());
            return;
        }
    }
}

struct CellContent {
    QTextDocumentFragment fragment;
    QTextCharFormat cellFormat;
    QTextBlockFormat firstBlockFormat;
};

CellContent content(const QTextTableCell &cell) {
    QTextCursor cursor = cell.firstCursorPosition();
    cursor.setPosition(cell.lastCursorPosition().position(), QTextCursor::KeepAnchor);
    return {QTextDocumentFragment(cursor), cell.format(), cell.firstCursorPosition().blockFormat()};
}

bool simpleCells(QTextTable *table) {
    for (int row = 0; row < table->rows(); ++row) for (int column = 0; column < table->columns(); ++column) {
        const QTextTableCell cell = table->cellAt(row, column);
        if (cell.rowSpan() != 1 || cell.columnSpan() != 1) return false;
        for (QTextFrame *frame : table->childFrames()) if (qobject_cast<QTextTable *>(frame)) return false;
    }
    return true;
}

bool primaryLabel(QString label) {
    label = label.trimmed();
    label.remove(QLatin1Char(':'));
    label.remove(QChar(0xff1a));
    label = label.trimmed();
    return label == QStringLiteral("客户端版本") || label == QStringLiteral("昵称")
        || label == QStringLiteral("Client version") || label == QStringLiteral("Nickname");
}

void reshape(QTextTable *table, int pairCount, int columns) {
    QVector<CellContent> cells;
    cells.reserve(pairCount * 2);
    for (int pair = 0; pair < pairCount; ++pair) {
        const int row = table->columns() == 2 ? pair : pair / 2;
        const int column = table->columns() == 2 ? 0 : (pair % 2) * 2;
        cells.append(content(table->cellAt(row, column)));
        cells.append(content(table->cellAt(row, column + 1)));
    }
    // 先复制完整富文本片段再清空原单元格，调整的始终是同一个原表格对象。
    for (int row = 0; row < table->rows(); ++row) for (int column = 0; column < table->columns(); ++column) {
        QTextCursor cursor = table->cellAt(row, column).firstCursorPosition();
        cursor.setPosition(table->cellAt(row, column).lastCursorPosition().position(), QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
    }
    if (columns == 4) table->insertColumns(2, 2);
    else table->removeColumns(2, 2);
    const int rows = columns == 4 ? (pairCount + 1) / 2 : pairCount;
    if (table->rows() > rows) table->removeRows(rows, table->rows() - rows);
    else if (table->rows() < rows) table->insertRows(table->rows(), rows - table->rows());
    for (int index = 0; index < cells.size(); ++index) {
        const int row = index / columns, column = index % columns;
        QTextTableCell cell = table->cellAt(row, column);
        cell.setFormat(cells.at(index).cellFormat);
        QTextCursor cursor = cell.firstCursorPosition();
        cursor.insertFragment(cells.at(index).fragment);
        cursor = cell.firstCursorPosition();
        cursor.setBlockFormat(cells.at(index).firstBlockFormat);
    }
}

void compactTable(QTextDocument *document, int viewportWidth, int labelWidth = 88) {
    const bool wide = viewportWidth >= 720;
    auto tables = document->findChildren<QTextTable *>();
    std::sort(tables.begin(), tables.end(), [](QTextTable *left, QTextTable *right) { return left->firstPosition() < right->firstPosition(); });
    for (QTextTable *table : tables) {
        QTextTableFormat format = table->format();
        const int markedPairs = format.intProperty(CompactPairsProperty);
        const int pairs = markedPairs > 0 ? markedPairs : table->rows();
        if (pairs < 1 || pairs > 12 || (table->columns() != 2 && !(table->columns() == 4 && markedPairs > 0))
            || !primaryLabel(table->cellAt(0, 0).firstCursorPosition().block().text()) || !simpleCells(table)) continue;
        const int wanted = wide ? 4 : 2;
        if (table->columns() != wanted) reshape(table, pairs, wanted);
        format = table->format();
        QTextTableFormat updated = format;
        QVector<QTextLength> widths{QTextLength(QTextLength::FixedLength, labelWidth), QTextLength(QTextLength::VariableLength, 0)};
        if (wanted == 4) widths << QTextLength(QTextLength::FixedLength, labelWidth) << QTextLength(QTextLength::VariableLength, 0);
        updated.setColumnWidthConstraints(widths);
        updated.setCellPadding(4);
        // 四列表在奇数内容宽度下会向上取整一像素，预留两逻辑像素使原表始终落在视口内。
        const QTextFrameFormat root = document->rootFrame()->frameFormat();
        const qreal available = qMax<qreal>(1, viewportWidth - root.leftMargin() - root.rightMargin() - 2);
        updated.setWidth(QTextLength(QTextLength::FixedLength, available));
        updated.setProperty(CompactPairsProperty, pairs);
        if (updated != format) table->setFormat(updated);
        return;
    }
}

class Observer final : public QObject {
public:
    explicit Observer(QTextEdit *edit) : QObject(edit), view(edit) {
        setObjectName(QString::fromLatin1(ObserverName));
        edit->installEventFilter(this);
        edit->viewport()->installEventFilter(this);
    }
    void prepare() {
        if (!enabled(view)) return;
        if (document != view->document()) {
            disconnect(changed);
            document = view->document();
            if (document) changed = connect(document, &QTextDocument::contentsChanged, this, [this] { queue(); });
        }
        queue();
    }
protected:
    bool eventFilter(QObject *, QEvent *event) override {
        switch (event->type()) {
        case QEvent::Show: case QEvent::Resize: case QEvent::LayoutRequest: case QEvent::Paint:
            if (view && document != view->document()) prepare();
            else if (event->type() != QEvent::Paint) queue();
            break;
        default: break;
        }
        return false;
    }
private:
    QPointer<QTextEdit> view;
    QPointer<QTextDocument> document;
    QMetaObject::Connection changed;
    bool busy = false, pending = false;
    void queue() {
        if (busy || pending || !enabled(view)) return;
        pending = true;
        QTimer::singleShot(0, this, [this] {
            pending = false;
            if (!enabled(view)) return;
            if (document != view->document()) { prepare(); return; }
            if (!document) return;
            QScopedValueRollback<bool> guard(busy, true);
            QTextFrame *root = document->rootFrame();
            QTextFrameFormat format = root->frameFormat();
            if (format.leftMargin() != 18 || format.rightMargin() != 18 || format.topMargin() != 12 || format.bottomMargin() != 12) {
                format.setLeftMargin(18); format.setRightMargin(18); format.setTopMargin(12); format.setBottomMargin(12);
                root->setFrameFormat(format);
            }
            if (view->property("maclightInspector").toBool()) {
                while (removeInspectorAvatar(document)) {}
                if (clientInfo(document)) {
                    for (int guard = 0; guard < 3 && syncClientVersion(document); ++guard) {}
                    arrangeInspectorStatus(document);
                    for (int guard = 0; guard < 4 && sinkLargeImages(document); ++guard) {}
                }
            }
            else compactAvatar(document);
            compactTable(document, view->viewport()->width(), view->property("maclightInspector").toBool() ? 76 : 88);
        });
    }
};
}

void prepareCompactProfile(QTextEdit *view) {
    if (!enabled(view) || !qApp || QThread::currentThread() != qApp->thread()) return;
    for (QObject *child : view->children()) if (child->objectName() == QString::fromLatin1(ObserverName)) {
        if (auto *observer = dynamic_cast<Observer *>(child)) { observer->prepare(); return; }
    }
    auto *observer = new Observer(view);
    observer->prepare();
}

