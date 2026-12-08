// 详情图标绕过富文本图片的位图缩放路径，直接在目标设备绘制已知语义的 SVG。
#include "InfoIconAppearance.h"
#include "NativeAvatar.h"
#include <QtWidgets/QApplication>
#include <QtWidgets/QTextEdit>
#include <QtGui/QAbstractTextDocumentLayout>
#include <QtGui/QTextDocument>
#include <QtGui/QTextImageFormat>
#include <QtGui/QPainter>
#include <QtGui/QImage>
#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QSharedPointer>
#include <QtCore/QThread>
#include <QtCore/QUrl>
#include <QtCore/QtMath>
#include <QtSvg/QSvgRenderer>
#include <cmath>

namespace {
constexpr qreal VisualIconSize=24;

class InfoVectorHandler final : public QObject,public QTextObjectInterface {
public:
    InfoVectorHandler(QAbstractTextDocumentLayout *layout,QTextObjectInterface *original)
        : QObject(layout),previous(original) {
        setObjectName(QStringLiteral("maclightInfoVectorHandler"));
        QFile file(QStringLiteral(":/maclight/icons/icon-manifest.json"));
        if(file.open(QIODevice::ReadOnly)) mappings=QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("mappings")).toObject();
        connect(layout,&QObject::destroyed,this,[this] { previous=nullptr; });
        if(auto *component=dynamic_cast<QObject *>(original)) connect(component,&QObject::destroyed,this,[this] { previous=nullptr; });
    }

    // 使用公开的 Qt 接口标识供 registerHandler 识别，无自定义信号槽，也不需要新增运行依赖。
    void *qt_metacast(const char *name) override {
        if(name && qstrcmp(name,"org.qt-project.Qt.QTextObjectInterface")==0) return static_cast<QTextObjectInterface *>(this);
        return QObject::qt_metacast(name);
    }

    QSizeF intrinsicSize(QTextDocument *document,int position,const QTextFormat &format) override {
        // 保留原生按字体度量计算的图片占位，避免改变行高、列宽与链接位置。
        if(previous) return previous->intrinsicSize(document,position,format);
        const auto image=format.toImageFormat();
        return QSizeF(image.width()>0 ? image.width() : VisualIconSize,image.height()>0 ? image.height() : VisualIconSize);
    }

    void drawObject(QPainter *painter,const QRectF &rectangle,QTextDocument *document,int position,const QTextFormat &format) override {
        const QString role=semanticRole(format);
        if(role.isEmpty()) {
            if(!drawRoundedPicture(painter,rectangle,document,position,format) && previous)
                previous->drawObject(painter,rectangle,document,position,format);
            return;
        }
        const QString filename=mappings.value(role).toString();
        auto renderer=renderers.find(filename);
        if(renderer==renderers.end()) {
            auto svg=QSharedPointer<QSvgRenderer>::create(QStringLiteral(":/maclight/icons/")+filename);
            svg->setAspectRatioMode(Qt::KeepAspectRatio);
            renderer=renderers.insert(filename,svg);
        }
        if(filename.isEmpty() || !renderer.value()->isValid() || !painter || rectangle.isEmpty()) {
            if(previous) previous->drawObject(painter,rectangle,document,position,format);
            return;
        }
        // 图形固定二十四逻辑像素，并在原槽内居中；小槽不溢出，非正方槽也不拉伸图形。
        const qreal side=qMin(VisualIconSize,qMin(rectangle.width(),rectangle.height()));
        const QRectF target(rectangle.center().x()-side/2,rectangle.center().y()-side/2,side,side);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing,true);
        renderer.value()->render(painter,target);
        painter->restore();
        setProperty("maclightVectorDrawCount",property("maclightVectorDrawCount").toULongLong()+1);
    }

private:
    QTextObjectInterface *previous=nullptr;
    QJsonObject mappings;
    QHash<QString,QSharedPointer<QSvgRenderer>> renderers;

    bool drawRoundedPicture(QPainter *painter,const QRectF &rectangle,QTextDocument *document,int position,const QTextFormat &format) {
        if(!previous || !painter || !format.isImageFormat() || rectangle.isEmpty()) return false;
        const QUrl url(format.toImageFormat().name());const QString scheme=url.scheme().toLower(),filename=url.fileName().toLower();
        // 小语义图、国旗与徽记继续沿原处理器；只对照片和原大图槽做内部视觉蒙版。
        if(scheme.contains(QStringLiteral("icon")) || scheme.contains(QStringLiteral("flag")) || scheme.contains(QStringLiteral("badge"))) return false;
        const qreal shorter=qMin(rectangle.width(),rectangle.height());
        const bool avatar=scheme.contains(QStringLiteral("avatar")) || filename.startsWith(QStringLiteral("avatar_"));
        const bool banner=scheme.contains(QStringLiteral("banner")) || filename.contains(QStringLiteral("banner"))
            || (rectangle.width()>=rectangle.height()*1.8 && shorter>=24);
        if((avatar && shorter<24) || (!avatar && !banner && shorter<48)) return false;
        const qreal ratio=painter->device()->devicePixelRatioF();
        const qreal pixelWidth=rectangle.width()*ratio,pixelHeight=rectangle.height()*ratio;
        if(!std::isfinite(ratio) || ratio<=0 || ratio>16 || !std::isfinite(pixelWidth) || !std::isfinite(pixelHeight)
            || pixelWidth<=0 || pixelHeight<=0 || pixelWidth>8192 || pixelHeight>8192 || pixelWidth*pixelHeight>8*1024*1024) return false;
        QImage native(QSize(qCeil(pixelWidth),qCeil(pixelHeight)),QImage::Format_ARGB32_Premultiplied);
        if(native.isNull()) return false;
        native.setDevicePixelRatio(ratio);native.fill(Qt::transparent);
        {
            QPainter imagePainter(&native);imagePainter.setRenderHints(painter->renderHints());
            imagePainter.translate(-rectangle.topLeft());imagePainter.setClipRect(rectangle);
            // 原图仍由原处理器绘制一次，不读取新资源、不改文档，也不缩改原图片占位。
            previous->drawObject(&imagePainter,rectangle,document,position,format);
        }
        const QImage rounded=antialiasedGlassImage(native,avatar ? 6 : 12,ratio);
        const QImage &image=rounded.isNull() ? native : rounded;
        painter->save();painter->setClipRect(rectangle,Qt::IntersectClip);painter->setRenderHint(QPainter::SmoothPixmapTransform,true);
        painter->drawImage(rectangle,image,QRectF(0,0,image.width(),image.height()));painter->restore();
        setProperty("maclightRoundedImageDrawCount",property("maclightRoundedImageDrawCount").toULongLong()+1);
        return true;
    }

    QString semanticRole(const QTextFormat &format) const {
        if(!format.isImageFormat()) return QString();
        const QUrl url(format.toImageFormat().name());
        if(url.scheme().compare(QStringLiteral("iconpath"),Qt::CaseInsensitive)!=0 || !url.host().isEmpty()) return QString();
        QString role=url.path();
        if(role.startsWith(QLatin1Char('/'))) role.remove(0,1);
        static const QSet<QString> allowed={QStringLiteral("INPUT_MUTED"),QStringLiteral("INPUT_MUTED_LOCAL"),QStringLiteral("HARDWARE_INPUT_MUTED"),QStringLiteral("OUTPUT_MUTED"),QStringLiteral("HARDWARE_OUTPUT_MUTED"),QStringLiteral("PLAYER_OFF"),QStringLiteral("PLAYER_ON"),QStringLiteral("PLAYER_COMMANDER_OFF"),QStringLiteral("PLAYER_COMMANDER_ON"),QStringLiteral("PLAYER_WHISPER"),QStringLiteral("AWAY")};
        if(!allowed.contains(role) || mappings.value(role).toString().isEmpty()) return QString();
        return role;
    }
};
}

bool installInfoIconAppearance(QTextEdit *view) {
    if(!view || !qApp || QThread::currentThread()!=qApp->thread() || view->objectName()!=QStringLiteral("InfoFrame")) return false;
    QTextDocument *document=view->document();
    QAbstractTextDocumentLayout *layout=document ? document->documentLayout() : nullptr;
    if(!layout) return false;
    for(QObject *child:layout->children()) {
        if(child->objectName()!=QStringLiteral("maclightInfoVectorHandler")) continue;
        if(layout->handlerForObject(QTextFormat::ImageObject)==qobject_cast<QTextObjectInterface *>(child)) return true;
    }
    QTextObjectInterface *original=layout->handlerForObject(QTextFormat::ImageObject);
    if(!original) return false;
    auto *handler=new InfoVectorHandler(layout,original);
    layout->registerHandler(QTextFormat::ImageObject,handler);
    if(layout->handlerForObject(QTextFormat::ImageObject)!=static_cast<QTextObjectInterface *>(handler)) { delete handler; return false; }
    view->setProperty("maclightInfoVectorReady",true);
    document->markContentsDirty(0,document->characterCount());
    view->viewport()->update();
    return true;
}
