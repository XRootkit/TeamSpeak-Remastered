// 用户行的独立展示代理：保留原模型、原委托的文本、徽记、编辑与事件接口。
#include "UserListAppearance.h"
#include <functional>
#include "NativeAvatar.h"
#include "BackgroundAppearance.h"
#include "ThemeEngine.h"
#include <QtWidgets/QApplication>
#include <QtWidgets/QTreeView>
#include <QtWidgets/QStyledItemDelegate>
#include <QtWidgets/QItemDelegate>
#include <QtWidgets/QStyleOptionViewItem>
#include <QtWidgets/QStyle>
#include <QtCore/QPointer>
#include <QtCore/QAbstractProxyModel>
#include <QtCore/QPersistentModelIndex>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEasingCurve>
#include <QtCore/QTimer>
#include <QtCore/QRegularExpression>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QFile>
#include <QtCore/QUrl>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QCache>
#include <QtCore/QStandardPaths>
#include <QtCore/QtMath>
#include <QtGui/QImageReader>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QLinearGradient>
#include <QtGui/QTextDocumentFragment>
#include <QtGui/QHelpEvent>
#include <QtSvg/QSvgRenderer>

namespace {
constexpr int StatusSize=16,AvatarSize=24,AvatarGap=6,TextGap=6;
constexpr int AddedWidth=AvatarSize+AvatarGap+TextGap;

struct RowSurfaceTokens {
    QColor accent{127,158,181},hover{255,255,255},base{250,251,252},text{28,28,30};
    int selectionAlpha=36,hoverAlpha=15;
    qreal radius=12,accentBarWidth=2;
};

// 行选中、悬停与文字颜色随主题引擎变化；圆角、强调条宽度仍取主题配置
const RowSurfaceTokens &rowSurfaceTokens() {
    static RowSurfaceTokens tokens;
    static quint64 revision=0;
    static bool shapeLoaded=false;
    if(!shapeLoaded) {
        shapeLoaded=true;
        QFile file(QStringLiteral(":/maclight/theme.json"));
        if(file.open(QIODevice::ReadOnly)) {
            const QJsonObject rows=QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("rowSelection")).toObject();
            tokens.radius=qBound<qreal>(0,rows.value(QStringLiteral("radius")).toDouble(6),16);
            tokens.accentBarWidth=qBound<qreal>(0,rows.value(QStringLiteral("accentBarWidth")).toDouble(3),8);
        }
    }
    if(revision!=themeRevision()) {
        revision=themeRevision();
        const ThemeColors &theme=themeColors();
        tokens.accent=theme.accent;tokens.accent.setAlpha(255);
        tokens.hover=theme.dark ? QColor(255,255,255) : QColor(0,0,0);
        tokens.base=theme.side;
        tokens.text=theme.text2;
        tokens.selectionAlpha=theme.dark ? 40 : 28;
        tokens.hoverAlpha=theme.dark ? 12 : 10;
    }
    return tokens;
}

struct RowTransitionFrame {
    qreal selected=0,hover=0;
    bool visible() const { return selected>0 || hover>0; }
};

// 只缓存展示权重；选区、悬停判定和模型数据仍完全由原视图决定。
class RowTransition final : public QObject {
public:
    RowTransition(QTreeView *view,QObject *owner):QObject(owner),tree(view) {
        clock.start();timer.setInterval(16);timer.setTimerType(Qt::PreciseTimer);
        connect(&timer,&QTimer::timeout,this,[this] { advance(); });
        bindModel();
    }

    RowTransitionFrame sample(const QModelIndex &index,const QStyleOptionViewItem &option) {
        bindModel();
        if(!tree || !index.isValid() || index.model()!=model) return {};
        const bool selected=option.state&QStyle::State_Selected;
        const bool hover=!selected && (option.state&QStyle::State_MouseOver)
            && (option.state&QStyle::State_Enabled) && (index.flags()&Qt::ItemIsEnabled);
        const qint64 now=clock.elapsed();
        const QPersistentModelIndex key(index);
        auto found=rows.find(key);
        if(found==rows.end()) {
            prune();
            Entry entry;
            // 首次看到的既有选中行直接稳定显示，避免打开窗口时闪烁。
            entry.from.selected=entry.target.selected=selected?1:0;
            entry.target.hover=hover?1:0;
            entry.started=now;entry.used=++serial;entry.moving=hover;
            found=rows.insert(key,entry);
        }
        Entry &entry=found.value();
        RowTransitionFrame value=current(entry,now);
        if(entry.target.selected!=(selected?1:0) || entry.target.hover!=(hover?1:0)) {
            entry.from=value;entry.target={selected?1.0:0.0,hover?1.0:0.0};
            entry.started=now;entry.moving=true;
        }
        entry.used=++serial;
        if(entry.moving && !timer.isActive()) timer.start();
        return value;
    }

private:
    struct Entry {
        RowTransitionFrame from,target;
        qint64 started=0;
        quint64 used=0;
        bool moving=false;
    };
    static constexpr qint64 Duration=100;
    static constexpr int Capacity=512;
    QPointer<QTreeView> tree;
    QPointer<QAbstractItemModel> model;
    QHash<QPersistentModelIndex,Entry> rows;
    QElapsedTimer clock;
    QTimer timer;
    const QEasingCurve easing=[] {
        QEasingCurve value(QEasingCurve::BezierSpline);
        value.addCubicBezierSegment(QPointF(.25,.46),QPointF(.45,.94),QPointF(1,1));
        return value;
    }();
    quint64 serial=0;
    QMetaObject::Connection resetConnection,destroyConnection;

    void clear() { timer.stop();rows.clear(); }
    void bindModel() {
        QAbstractItemModel *currentModel=tree?tree->model():nullptr;
        if(model==currentModel) return;
        disconnect(resetConnection);disconnect(destroyConnection);clear();model=currentModel;
        if(model) {
            resetConnection=connect(model,&QAbstractItemModel::modelReset,this,[this] { clear(); });
            destroyConnection=connect(model,&QObject::destroyed,this,[this] { clear();model=nullptr; });
        }
    }
    RowTransitionFrame current(Entry &entry,qint64 now) {
        if(!entry.moving) return entry.target;
        const qreal progress=qBound<qreal>(0,qreal(now-entry.started)/Duration,1);
        if(progress>=1) { entry.moving=false;entry.from=entry.target;return entry.target; }
        const qreal eased=easing.valueForProgress(progress);
        return {entry.from.selected+(entry.target.selected-entry.from.selected)*eased,
            entry.from.hover+(entry.target.hover-entry.from.hover)*eased};
    }
    void prune() {
        for(auto it=rows.begin();it!=rows.end();) if(!it.key().isValid()) it=rows.erase(it);else ++it;
        if(rows.size()<Capacity) return;
        auto oldest=rows.begin();
        for(auto it=rows.begin();it!=rows.end();++it) if(it->used<oldest->used) oldest=it;
        rows.erase(oldest);
    }
    void advance() {
        if(!tree || !tree->viewport() || QCoreApplication::closingDown()) { clear();return; }
        bindModel();
        const qint64 now=clock.elapsed();bool moving=false;
        for(auto it=rows.begin();it!=rows.end();) {
            if(!it.key().isValid()) { it=rows.erase(it);continue; }
            if(it->moving) {
                current(it.value(),now);moving=moving||it->moving;
                const QRect rectangle=tree->visualRect(it.key());
                if(tree->isVisible() && rectangle.intersects(tree->viewport()->rect()))
                    tree->viewport()->update(QRect(0,rectangle.top(),tree->viewport()->width(),rectangle.height()));
            }
            ++it;
        }
        if(!moving || !tree->isVisible()) timer.stop();
    }
};

void paintRowSurface(QPainter *painter,const QStyleOptionViewItem &option,const RowTransitionFrame &frame) {
    if(!frame.visible() || option.rect.isEmpty()) return;
    const auto &tokens=rowSurfaceTokens();
    // 交叉过渡先合成一次色罩，避免选中与悬停同时叠色导致底板变实。
    const qreal selectedAlpha=tokens.selectionAlpha*frame.selected,hoverAlpha=tokens.hoverAlpha*frame.hover;
    const qreal alpha=selectedAlpha+hoverAlpha;
    if(alpha<=0) return;
    QColor fill(qRound((tokens.accent.red()*selectedAlpha+tokens.hover.red()*hoverAlpha)/alpha),
        qRound((tokens.accent.green()*selectedAlpha+tokens.hover.green()*hoverAlpha)/alpha),
        qRound((tokens.accent.blue()*selectedAlpha+tokens.hover.blue()*hoverAlpha)/alpha),qBound(0,qRound(alpha),255));
    const QRectF rectangle(option.rect);
    const qreal radius=qMin(tokens.radius,qMin(rectangle.width(),rectangle.height())/2);
    QPainterPath shape;shape.addRoundedRect(rectangle,radius,radius);
    painter->save();painter->setRenderHint(QPainter::Antialiasing,true);
    // B 方案为平面底板：单次实色覆盖，不叠加光泽渐变与内描边。
    painter->setPen(Qt::NoPen);painter->setBrush(fill);painter->drawPath(shape);
    if(frame.selected>0 && tokens.accentBarWidth>0) {
        painter->setClipPath(shape,Qt::IntersectClip);
        QColor bar=tokens.accent;bar.setAlpha(qBound(0,qRound(255*frame.selected),255));
        painter->fillRect(QRectF(rectangle.left(),rectangle.top(),tokens.accentBarWidth,rectangle.height()),bar);
    }
    painter->restore();
}

void restoreRowBase(QPainter *painter,QTreeView *tree,const QRect &rectangle) {
    if(!paintBackgroundUnderlay(*painter,tree->viewport(),rectangle)) painter->fillRect(rectangle,rowSurfaceTokens().base);
}

QString localAvatarPath(const QString &decoded) {
    if(decoded.startsWith(QStringLiteral("\\\\")) || decoded.startsWith(QStringLiteral("//"))) return QString();
    const QUrl url(decoded);
    if(!url.host().isEmpty()) return QString();
    const QString local=url.isLocalFile() ? QDir::cleanPath(url.toLocalFile()) : decoded;
    if(!url.isLocalFile() && !url.scheme().isEmpty() && url.scheme().size()!=1) return QString();
    static const QRegularExpression drive(QStringLiteral(R"rx(\A[A-Za-z]:[/\\])rx"));
    // 在任何文件元数据查询之前拒绝共享路径及编码后的共享路径。
    if(!drive.match(local).hasMatch() || local.contains(QChar::Null)) return QString();
    return QDir::cleanPath(local);
}

QString avatarSource(const QString &html) {
    // 只采用原生用户提示中明确标记的头像单元格，不会把国家旗帜或群组徽记当头像。
    static const QRegularExpression cell(QStringLiteral(R"rx(<td\b[^>]*\bclass\s*=\s*(["'])([^"']*)\1[^>]*>([\s\S]*?)</td\s*>)rx"),QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression image(QStringLiteral(R"rx(<img\b[^>]*\bsrc\s*=\s*(["'])(.*?)\1)rx"),QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    auto cells=cell.globalMatch(html);
    while(cells.hasNext()) {
        const auto match=cells.next();
        if(!match.captured(2).split(spaces,Qt::SkipEmptyParts).contains(QStringLiteral("avatar"),Qt::CaseInsensitive)) continue;
        const auto source=image.match(match.captured(3));
        if(source.hasMatch()) return localAvatarPath(QTextDocumentFragment::fromHtml(source.captured(2)).toPlainText());
    }
    return QString();
}

bool nativeAvatarIndex(QModelIndex index) {
    for(int depth=0;depth<8 && index.isValid();++depth) {
        const auto *model=index.model();
        if(model->inherits("TreeModel")) return true;
        const auto *proxy=qobject_cast<const QAbstractProxyModel *>(model);
        if(!proxy) return false;
        index=proxy->mapToSource(index);
    }
    // 不对未知的过深代理链读取提示角色，避免间接调用原模型的头像懒加载路径。
    return index.isValid();
}

bool isLocalAvatar(const QFileInfo &file) {
    QStringList roots{QCoreApplication::applicationDirPath()+QStringLiteral("/config/cache"),QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)+QStringLiteral("/cache")};
    const QString roaming=qEnvironmentVariable("APPDATA");
    if(!roaming.isEmpty()) roots.append(roaming+QStringLiteral("/TS3Client/cache"));
    const QString configured=nativeAvatarCacheRoot();
    if(!configured.isEmpty()) roots.append(configured);
    const QString path=QDir::cleanPath(file.absoluteFilePath());
    bool allowed=false;
    for(const QString &root:roots) if(path.startsWith(QDir::cleanPath(root)+QLatin1Char('/'),Qt::CaseInsensitive)) { allowed=true; break; }
    if(!allowed) return false;
    const QString canonical=file.canonicalFilePath();
    if(canonical.isEmpty() || canonical.startsWith(QStringLiteral("//")) || canonical.startsWith(QStringLiteral("\\\\"))) return false;
    for(const QString &root:roots) {
        const QString base=QDir::cleanPath(root)+QLatin1Char('/');
        if(canonical.startsWith(base,Qt::CaseInsensitive)) return true;
    }
    return false;
}

QByteArray rasterAvatarFormat(const QString &path) {
    QFile file(path);
    if(!file.open(QIODevice::ReadOnly)) return QByteArray();
    const QByteArray bytes=file.read(32);
    if(bytes.startsWith(QByteArray::fromHex("89504e470d0a1a0a"))) return QByteArrayLiteral("png");
    if(bytes.startsWith(QByteArray::fromHex("ffd8ff"))) return QByteArrayLiteral("jpeg");
    if(bytes.startsWith("GIF87a") || bytes.startsWith("GIF89a")) return QByteArrayLiteral("gif");
    if(bytes.startsWith("BM")) return QByteArrayLiteral("bmp");
    if(bytes.startsWith("RIFF") && bytes.mid(8,4)=="WEBP") return QByteArrayLiteral("webp");
    // 用户头像只解码明确的栅格格式，避免 SVG 头像的外部图片引用绕过缓存路径边界。
    return QByteArray();
}

class UserRowDelegate final : public QStyledItemDelegate {
public:
    UserRowDelegate(QTreeView *view,QAbstractItemDelegate *original,UserStatusResolver identify,UserStatusIcon draw)
        : QStyledItemDelegate(view),tree(view),previous(original),resolve(std::move(identify)),statusIcon(std::move(draw)) {
        setProperty("maclightUserRowDelegate",true);
        view->setProperty("maclightUserRowOriginalDelegateClass",original ? QString::fromLatin1(original->metaObject()->className()) : QString());
        view->setProperty("maclightUserRowOriginalDelegateStyled",qobject_cast<QStyledItemDelegate *>(original)!=nullptr);
        view->setProperty("maclightUserRowOriginalDelegateItem",qobject_cast<QItemDelegate *>(original)!=nullptr);
        transition=new RowTransition(view,this);
        if(original) {
            connect(original,&QAbstractItemDelegate::commitData,this,&QAbstractItemDelegate::commitData);
            connect(original,&QAbstractItemDelegate::closeEditor,this,&QAbstractItemDelegate::closeEditor);
            connect(original,&QAbstractItemDelegate::sizeHintChanged,this,&QAbstractItemDelegate::sizeHintChanged);
        }
        avatarClock.start();bindAvatarModel();
        avatarRefresh.setInterval(500);avatarRefresh.setTimerType(Qt::CoarseTimer);
        connect(&avatarRefresh,&QTimer::timeout,this,[this] {
            if(QCoreApplication::closingDown()) { avatarRefresh.stop();return; }
            bindAvatarModel();
            if(!tree || !tree->isVisible() || !tree->viewport()) return;
            const qint64 now=avatarClock.elapsed();
            const auto rows=avatarRows.keys();
            for(const auto &index:rows) {
                const auto previous=avatarRows.constFind(index);
                if(!index.isValid() || previous==avatarRows.cend()) continue;
                if(now-previous->refreshed<1000 || !tree->visualRect(index).intersects(tree->viewport()->rect())) continue;
                const QString identity=previous->identity;
                const AvatarEntry updated=resolveAvatar(index,now);
                if(!index.isValid() || index.model()!=avatarModel) continue;
                avatarRows.insert(index,updated);
                // 仅照片来源或缓存身份改变时重画原行，不周期性重绘整个列表和材质。
                if(identity!=updated.identity) updateEditorRow(index);
            }
        });
        avatarRefresh.start();
    }

    void paint(QPainter *painter,const QStyleOptionViewItem &option,const QModelIndex &index) const override {
        if(!painter || !tree) { nativePaint(painter,option,index); return; }
        const_cast<UserRowDelegate *>(this)->bindAvatarModel();
        const QString role=status(index);
        QStyleOptionViewItem display=option;
        if(!role.isEmpty()) {
            initStyleOption(&display,index);
            display.palette.setColor(QPalette::Text,rowSurfaceTokens().text);
            display.palette.setColor(QPalette::HighlightedText,rowSurfaceTokens().text);
        }
        display.state&=~QStyle::State_HasFocus;
        const RowTransitionFrame frame=transition->sample(index,display);
        // 透明视口的增量重绘也必须先复原原条目矩形；短名字不能叠在旧长名字上。
        // 只清原委托区域，保留原缩进、分支箭头及条目外的其它控件。
        painter->save();painter->setClipRect(display.rect,Qt::IntersectClip);
        restoreRowBase(painter,tree,display.rect);
        paintRowSurface(painter,display,frame);
        painter->restore();
        QStyleOptionViewItem native=display;
        if(!previous || qobject_cast<QItemDelegate *>(previous.data()) || qobject_cast<QStyledItemDelegate *>(previous.data())) {
            // 两类原生委托都可能再次绘制矩形选中底；只关闭局部画刷填充，保留颜色供原图标着色。
            // Selected 状态、图标模式、字体和其它调色板角色仍沿用原值，原树QSS同步保持透明。
            for(QPalette::ColorGroup group:{QPalette::Active,QPalette::Inactive,QPalette::Disabled}) {
                QBrush highlight=native.palette.brush(group,QPalette::Highlight);
                highlight.setStyle(Qt::NoBrush);native.palette.setBrush(group,QPalette::Highlight,highlight);
            }
        }
        if(role.isEmpty()) {
            nativePaint(painter,native,index);
            restoreEditorBase(painter,display,index,frame);
            return;
        }
        const QStyle *style=tree->style();
        QRect statusRect=style->subElementRect(QStyle::SE_ItemViewItemDecoration,&display,tree);
        if(statusRect.isEmpty()) statusRect=QRect(display.rect.left()+3,display.rect.center().y()-StatusSize/2,StatusSize,StatusSize);
        statusRect=QRect(statusRect.left(),display.rect.top()+(display.rect.height()-StatusSize)/2,StatusSize,StatusSize);
        const int split=statusRect.right()+1;
        const QRect avatarRect(split+AvatarGap,display.rect.top()+(display.rect.height()-AvatarSize)/2,AvatarSize,AvatarSize);

        // 只缩进原委托的绘制矩形；字体仍在目标设备矢量绘制，右侧徽记继续沿原右边界排布。
        // 不把原生用户行截成图片，不改变原模型、排序、昵称或权限标识。
        painter->save();
        painter->setClipRect(display.rect,Qt::IntersectClip);
        QStyleOptionViewItem shifted=native;
        shifted.rect.adjust(avatarInset(),0,0,0);
        // 离开的用户：昵称与头像整体降到 58% 不透明度，状态图标、头像角标和“离开”标签保持清晰
        const bool away=role==QStringLiteral("AWAY");
        if(away) painter->setOpacity(0.58);
        nativePaint(painter,shifted,index);
        painter->setOpacity(1.0);
        QRect oldStatus=style->subElementRect(QStyle::SE_ItemViewItemDecoration,&shifted,tree);
        if(oldStatus.isEmpty()) oldStatus=statusRect.translated(avatarInset(),0);
        const auto restoreSlot = [&](const QRect &slot) {
            painter->save();painter->setClipRect(slot,Qt::IntersectClip);
            restoreRowBase(painter,tree,slot);
            paintRowSurface(painter,display,frame);
            painter->restore();
        };
        restoreSlot(oldStatus.adjusted(-1,-1,1,1));
        // 状态位先复原行底色再绘制单一语义 SVG，避免旧状态残影、反光或全局交互染色。
        restoreSlot(statusRect.adjusted(-1,-1,1,1));
        const QIcon selectedIcon=role==QStringLiteral("native-user") ? qvariant_cast<QIcon>(index.data(Qt::DecorationRole)) : statusIcon(role);
        selectedIcon.paint(painter,statusRect,Qt::AlignCenter,QIcon::Normal,QIcon::Off);
        if(avatarInset()>0) {
            if(away) painter->setOpacity(0.58);
            drawAvatar(painter,avatarRect,index,role);
            painter->setOpacity(1.0);
        }
        if(away) paintAwayMarks(painter,shifted,avatarInset()>0 ? avatarRect : QRect(),[&](const QRect &slot) { restoreSlot(slot); });
        painter->restore();
        restoreEditorBase(painter,display,index,frame);
    }
    QSize sizeHint(const QStyleOptionViewItem &option,const QModelIndex &index) const override {
        QSize size=previous ? previous->sizeHint(option,index) : QStyledItemDelegate::sizeHint(option,index);
        if(!status(index).isEmpty()) size.rwidth()+=avatarInset();
        size.setHeight(33);
        return size;
    }
    QWidget *createEditor(QWidget *parent,const QStyleOptionViewItem &option,const QModelIndex &index) const override {
        const QStyleOptionViewItem shifted=bodyOption(option,index);
        QWidget *editor=previous ? previous->createEditor(parent,shifted,index) : QStyledItemDelegate::createEditor(parent,shifted,index);
        if(editor && previous) {
            // 仅保留视图随后安装的本代理，由它直接转发原过滤器，避免关闭时重复提交。
            editor->removeEventFilter(previous);
        }
        if(editor) {
            const QPersistentModelIndex persistent(index);editors.insert(persistent,editor);
            connect(editor,&QObject::destroyed,this,[this,persistent,editor] {
                for(auto it=editors.begin();it!=editors.end();) {
                    if(!it.key().isValid() || it.value().isNull() || it.value().data()==editor) it=editors.erase(it);
                    else ++it;
                }
                updateEditorRow(persistent);
            });
            updateEditorRow(persistent);
        }
        return editor;
    }
    void setEditorData(QWidget *editor,const QModelIndex &index) const override { if(previous) previous->setEditorData(editor,index); else QStyledItemDelegate::setEditorData(editor,index); }
    void setModelData(QWidget *editor,QAbstractItemModel *model,const QModelIndex &index) const override { if(previous) previous->setModelData(editor,model,index); else QStyledItemDelegate::setModelData(editor,model,index); }
    void updateEditorGeometry(QWidget *editor,const QStyleOptionViewItem &option,const QModelIndex &index) const override {
        const QStyleOptionViewItem shifted=bodyOption(option,index);
        if(previous) previous->updateEditorGeometry(editor,shifted,index); else QStyledItemDelegate::updateEditorGeometry(editor,shifted,index);
    }
    void destroyEditor(QWidget *editor,const QModelIndex &index) const override {
        const QPersistentModelIndex persistent(index);
        if(editors.value(persistent).data()==editor) editors.remove(persistent);
        if(previous) previous->destroyEditor(editor,index);
        else QStyledItemDelegate::destroyEditor(editor,index);
        updateEditorRow(persistent);
    }
    bool editorEvent(QEvent *event,QAbstractItemModel *model,const QStyleOptionViewItem &option,const QModelIndex &index) override {
        const QStyleOptionViewItem shifted=bodyOption(option,index);
        return previous ? previous->editorEvent(event,model,shifted,index) : QStyledItemDelegate::editorEvent(event,model,shifted,index);
    }
    bool helpEvent(QHelpEvent *event,QAbstractItemView *view,const QStyleOptionViewItem &option,const QModelIndex &index) override {
        QStyleOptionViewItem shifted=bodyOption(option,index);
        if(event && event->pos().x()<shifted.rect.left()) shifted=option;
        return previous ? previous->helpEvent(event,view,shifted,index) : QStyledItemDelegate::helpEvent(event,view,shifted,index);
    }

protected:
    bool eventFilter(QObject *watched,QEvent *event) override {
        if(previous) return previous->eventFilter(watched,event);
        return QStyledItemDelegate::eventFilter(watched,event);
    }

private:
    QPointer<QTreeView> tree;
    QPointer<QAbstractItemDelegate> previous;
    UserStatusResolver resolve;
    UserStatusIcon statusIcon;
    RowTransition *transition=nullptr;
    mutable QHash<qint64,QString> roles;
    struct AvatarEntry { QString source; QByteArray digest; QString identity; qint64 refreshed=0; };
    mutable QHash<QPersistentModelIndex,AvatarEntry> avatarRows;
    mutable QHash<QPersistentModelIndex,QPointer<QWidget>> editors;
    mutable QCache<QString,QImage> images{16*1024*1024};
    mutable QCache<QString,QImage> roundedImages{4*1024*1024};
    mutable QHash<QString,qint64> failedImages;
    mutable QSvgRenderer placeholder{QStringLiteral(":/maclight/controls/avatar-placeholder.svg")};
    QPointer<QAbstractItemModel> avatarModel;
    QMetaObject::Connection avatarChanged,avatarReset,avatarDestroyed;
    QElapsedTimer avatarClock;
    QTimer avatarRefresh;

    void bindAvatarModel() {
        QAbstractItemModel *model=tree?tree->model():nullptr;
        if(avatarModel==model) return;
        disconnect(avatarChanged);disconnect(avatarReset);disconnect(avatarDestroyed);
        avatarRows.clear();roles.clear();editors.clear();avatarModel=model;
        if(!model) return;
        avatarChanged=connect(model,&QAbstractItemModel::dataChanged,this,[this] { avatarRows.clear();roles.clear(); });
        avatarReset=connect(model,&QAbstractItemModel::modelReset,this,[this] {
            avatarRows.clear();roles.clear();editors.clear();failedImages.clear();
        });
        avatarDestroyed=connect(model,&QObject::destroyed,this,[this] {
            avatarRows.clear();roles.clear();editors.clear();avatarModel=nullptr;
        });
    }

    AvatarEntry resolveAvatar(const QModelIndex &index,qint64 now) const {
        AvatarEntry entry;entry.refreshed=now;
        entry.source=localAvatarPath(nativeUserAvatarPath(index,&entry.digest));
        if(entry.source.isEmpty() && !nativeAvatarIndex(index)) {
            // 非原生视图也只接纳明确的头像单元格，不把任意提示图片、旗帜或群组图标当作照片。
            const QVariant tooltip=index.data(Qt::ToolTipRole);
            if(tooltip.userType()==QMetaType::QString) entry.source=avatarSource(tooltip.toString());
        }
        const QFileInfo file(entry.source);
        if(!entry.source.isEmpty() && isLocalAvatar(file) && file.isFile() && file.isReadable()
            && file.size()>0 && file.size()<=8*1024*1024) {
            entry.identity=file.canonicalFilePath()+QLatin1Char('|')+QString::fromLatin1(entry.digest)+QLatin1Char('|')
                +QString::number(file.lastModified().toMSecsSinceEpoch())+QLatin1Char('|')
                +QString::number(file.metadataChangeTime().toMSecsSinceEpoch())+QLatin1Char('|')+QString::number(file.size());
        } else { entry.source.clear();entry.digest.clear(); }
        return entry;
    }

    int avatarInset() const { return tree && tree->property("maclightCompactRows").toBool()?0:AddedWidth; }
    // 离开标记：头像右下角黄色圆点 + 昵称后的“离开：理由”标签。
    // 原客户端开启“在昵称旁边显示离开消息”时会把“[理由]”画在昵称后面：擦掉这一段，理由改放进标签里。
    void paintAwayMarks(QPainter *painter,const QStyleOptionViewItem &body,const QRect &avatarRect,const std::function<void(const QRect &)> &erase) const {
        const ThemeColors &colors=themeColors();
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing,true);
        if(!avatarRect.isEmpty()) {
            const QRectF dot(avatarRect.right()-8.5,avatarRect.bottom()-8.5,11,11);
            painter->setPen(QPen(colors.side,2));painter->setBrush(colors.away);painter->drawEllipse(dot);
        }
        const QStyle *style=tree?tree->style():QApplication::style();
        const QRect textRect=style->subElementRect(QStyle::SE_ItemViewItemText,&body,tree);
        const int textLeft=textRect.isValid()?textRect.left():body.rect.left()+StatusSize+6;
        const int textRight=textRect.isValid()?textRect.right():body.rect.right();
        QFont font=body.font;font.setBold(false);font.setPixelSize(11);
        const QFontMetrics nameMetrics(body.font),tagMetrics(font);
        QString name=body.text,reason;
        static const QRegularExpression trailing(QStringLiteral("^(.*?)\\s*\\[([^\\]]*)\\]\\s*$"));
        const QRegularExpressionMatch match=trailing.match(body.text);
        // 只有整段昵称完整显示（未被省略）时才擦除原“[理由]”，否则保持原样只加“离开”标签
        if(match.hasMatch() && textLeft+nameMetrics.horizontalAdvance(body.text)<=textRight) {
            name=match.captured(1);reason=match.captured(2).trimmed();
            const int from=textLeft+nameMetrics.horizontalAdvance(name);
            const int to=textLeft+nameMetrics.horizontalAdvance(body.text)+2;
            if(erase) erase(QRect(from,body.rect.top(),to-from,body.rect.height()));
        }
        const int left=textLeft+nameMetrics.horizontalAdvance(name)+8;
        const int available=qMax(0,qMax(textRight,body.rect.right()-120)-left);
        QString label=reason.isEmpty() ? QStringLiteral("离开") : QStringLiteral("离开：")+reason;
        if(tagMetrics.horizontalAdvance(label)+12>available) label=tagMetrics.elidedText(label,Qt::ElideRight,qMax(0,available-12));
        const int width=tagMetrics.horizontalAdvance(label)+12,height=18;
        const QRect tag(left,body.rect.top()+(body.rect.height()-height)/2,width,height);
        if(!label.isEmpty() && width>24 && tag.right()<body.rect.right()-4) {
            painter->setPen(Qt::NoPen);painter->setBrush(colors.awayBg);painter->drawRoundedRect(tag,4,4);
            painter->setPen(colors.away);painter->setFont(font);painter->drawText(tag,Qt::AlignCenter,label);
        }
        painter->restore();
    }    QString status(const QModelIndex &index) const {
        if(!index.isValid() || index.column()!=0) return QString();
        const bool native=index.model() && index.model()->inherits("TreeModel");
        // 固定客户端的原模型公开此只读角色：零为服务器、一为频道、二为用户。
        // 用户的其它原生图标照常保留，不把离开等状态误判成发言或在线。
        if(native && index.data(Qt::UserRole).toInt()!=2) return QString();
        const QVariant value=index.data(Qt::DecorationRole);
        if(!value.canConvert<QIcon>()) return native ? QStringLiteral("native-user") : QString();
        const QIcon icon=qvariant_cast<QIcon>(value);
        if(icon.isNull()) return native ? QStringLiteral("native-user") : QString();
        const qint64 key=icon.cacheKey();
        const auto found=roles.constFind(key);
        if(found!=roles.cend()) return found.value();
        const QString resolved=resolve(icon);
        const QString role=resolved.isEmpty() && native ? QStringLiteral("native-user") : resolved;
        if(roles.size()>512) roles.clear();
        roles.insert(key,role);
        return role;
    }
    QStyleOptionViewItem bodyOption(const QStyleOptionViewItem &option,const QModelIndex &index) const {
        QStyleOptionViewItem shifted=option;
        if(!status(index).isEmpty()) shifted.rect.adjust(avatarInset(),0,0,0);
        return shifted;
    }
    void nativePaint(QPainter *painter,const QStyleOptionViewItem &option,const QModelIndex &index) const {
        const auto found=editors.constFind(QPersistentModelIndex(index));
        QWidget *editor=found==editors.cend() ? nullptr : found.value().data();
        const bool clipEditor=painter && tree && editor && editor->isVisible() && tree->viewport()->isAncestorOf(editor);
        if(clipEditor) {
            // 原编辑框可使用透明材质；其下只保留行底，避免旧DisplayRole与正在输入的文字重叠。
            // 原委托仍调用一次，原选中状态、编辑器、提交和取消接口均不变。
            painter->save();
            const QRect editorRect(editor->mapTo(tree->viewport(),QPoint()),editor->size());
            painter->setClipRegion(QRegion(option.rect).subtracted(QRegion(editorRect)),Qt::IntersectClip);
        }
        if(previous) previous->paint(painter,option,index); else QStyledItemDelegate::paint(painter,option,index);
        if(clipEditor) painter->restore();
    }
    void updateEditorRow(const QPersistentModelIndex &index) const {
        if(!tree || !tree->viewport() || !index.isValid()) return;
        const QRect row=tree->visualRect(index);
        if(!row.isEmpty()) tree->viewport()->update(QRect(0,row.top(),tree->viewport()->width(),row.height()));
    }
    void restoreEditorBase(QPainter *painter,const QStyleOptionViewItem &option,const QModelIndex &index,const RowTransitionFrame &frame) const {
        const auto found=editors.constFind(QPersistentModelIndex(index));
        QWidget *editor=found==editors.cend() ? nullptr : found.value().data();
        if(!painter || !tree || !editor || !editor->isVisible() || !tree->viewport()->isAncestorOf(editor)) return;
        const QRect rectangle=QRect(editor->mapTo(tree->viewport(),QPoint()),editor->size()).intersected(option.rect);
        if(rectangle.isEmpty()) return;
        // 部分原样式会替换调用者裁剪；绘制结束后再复原编辑框下层，确保不透出旧名字。
        // 只改编辑框背后的像素，编辑框自己的字形、光标、选区及输入事件仍由原控件处理。
        painter->save();painter->setClipRect(rectangle,Qt::IntersectClip);
        restoreRowBase(painter,tree,rectangle);paintRowSurface(painter,option,frame);
        painter->restore();
    }
    void drawAvatar(QPainter *painter,const QRect &rectangle,const QModelIndex &index,const QString &role) const {
        const qint64 now=avatarClock.elapsed();
        const QPersistentModelIndex persistent(index);
        auto found=avatarRows.find(persistent);
        if(found==avatarRows.end() || now-found->refreshed>=1000) {
            const AvatarEntry entry=resolveAvatar(index,now);
            for(auto it=avatarRows.begin();it!=avatarRows.end();) {
                if(!it.key().isValid()) it=avatarRows.erase(it);else ++it;
            }
            if(avatarRows.size()>512) avatarRows.clear();
            found=avatarRows.insert(persistent,entry);
        }
        const QString path=found->source;
        const QFileInfo file(path);
        const qreal ratio=painter->device()->devicePixelRatioF();
        const int side=qMax(AvatarSize,qCeil(AvatarSize*ratio));
        const bool allowed=!path.isEmpty() && isLocalAvatar(file);
        const QString key=allowed ? found->identity+QLatin1Char('|')+QString::number(side) : QString();
        QImage *image=images.object(key);
        const auto failed=failedImages.constFind(key);
        const bool recentlyFailed=failed!=failedImages.cend() && now-failed.value()<1000;
        if(!image && allowed && !recentlyFailed && file.isFile() && file.size()>0 && file.size()<=8*1024*1024) {
            const QByteArray format=rasterAvatarFormat(file.absoluteFilePath());
            QImageReader reader(file.absoluteFilePath(),format);
            reader.setAutoDetectImageFormat(false);
            reader.setDecideFormatFromContent(false);
            const QSize native=format.isEmpty() ? QSize() : reader.size();
            if(native.isValid() && native.width()<=4096 && native.height()<=4096 && qint64(native.width())*native.height()<=4*1024*1024) {
                reader.setAutoTransform(true);
                QSize target=native.scaled(side,side,Qt::KeepAspectRatioByExpanding);
                if(target.width()>512 || target.height()>512) target=native.scaled(512,512,Qt::KeepAspectRatio);
                target.setWidth(qMax(1,target.width())); target.setHeight(qMax(1,target.height()));
                reader.setScaledSize(target);
                QImage loaded=reader.read();
                if(!loaded.isNull()) {
                    const int cost=static_cast<int>(loaded.sizeInBytes());
                    images.insert(key,new QImage(std::move(loaded)),qMax(1,cost));
                    image=images.object(key);
                }
            }
            if(!image) {
                if(failedImages.size()>=256) failedImages.clear();
                failedImages.insert(key,now);
            } else failedImages.remove(key);
        }
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing,true);
        if(image) {
            painter->setRenderHint(QPainter::SmoothPixmapTransform,true);
            const QString roundedKey=key+QLatin1Char('|')+QString::number(ratio,'g',12);
            QImage *rounded=roundedImages.object(roundedKey);
            if(!rounded) {
                QImage cropped(QSize(side,side),QImage::Format_ARGB32_Premultiplied);cropped.fill(Qt::transparent);
                {
                    QPainter imagePainter(&cropped);imagePainter.setRenderHint(QPainter::SmoothPixmapTransform,true);
                    const int crop=qMin(image->width(),image->height());
                    imagePainter.drawImage(QRectF(0,0,side,side),*image,QRectF((image->width()-crop)/2.0,(image->height()-crop)/2.0,crop,crop));
                }
                // B 方案头像为圆形：真实照片按圆形蒙版裁切
                QImage masked=antialiasedRoundedImage(cropped,AvatarSize/2.0,ratio);
                if(!masked.isNull()) {
                    const int cost=static_cast<int>(masked.sizeInBytes());
                    roundedImages.insert(roundedKey,new QImage(std::move(masked)),qMax(1,cost));rounded=roundedImages.object(roundedKey);
                }
            }
            if(rounded) painter->drawImage(QRectF(rectangle),*rounded,QRectF(0,0,rounded->width(),rounded->height()));
            else {
                // 分配失败仍保留原照片，不改头像来源或把自定义照片替换成占位图。
                const int crop=qMin(image->width(),image->height());
                painter->drawImage(QRectF(rectangle),*image,QRectF((image->width()-crop)/2.0,(image->height()-crop)/2.0,crop,crop));
            }
        } else {
            // 未设置头像：彩色圆形 + 名字最后一个字，与个人语音条、资料栏一致
            paintInitialAvatar(painter,QRectF(rectangle),index.data(Qt::DisplayRole).toString());
        }
        // 正在发言：头像外加一圈发言色细环
        if(role==QStringLiteral("PLAYER_ON") || role==QStringLiteral("PLAYER_COMMANDER_ON")) {
            painter->setBrush(Qt::NoBrush);
            painter->setPen(QPen(themeColors().talk,1.6));
            painter->drawEllipse(QRectF(rectangle).adjusted(-2.2,-2.2,2.2,2.2));
        }
        painter->restore();
    }
};
}

void installUserListAppearance(QTreeView *view,UserStatusResolver resolver,UserStatusIcon icon) {
    if(!view || !view->itemDelegate() || view->itemDelegate()->property("maclightUserRowDelegate").toBool()) return;
    // 只替换绘制委托；原视图事件、选区、模型、拖放和右键菜单全部由原客户端处理。
    view->setItemDelegate(new UserRowDelegate(view,view->itemDelegate(),std::move(resolver),std::move(icon)));
}
