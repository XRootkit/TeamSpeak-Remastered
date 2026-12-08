#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QXmlStreamReader>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <cstdio>

// 应用图标直接从矢量按目标尺寸解码，不缩放已有位图。
static int renderApplicationIcon(const QString &sourcePath, const QString &outputPath) {
    QDir output(outputPath);
    if (!output.mkpath(QStringLiteral("."))) return 7;
    QJsonArray images;
    for (const int side : {16, 20, 24, 32, 40, 48, 64, 128, 256, 512}) {
        QImageReader reader(sourcePath, "svg");
        reader.setScaledSize(QSize(side, side));
        const QImage image = reader.read();
        if (image.isNull() || image.size() != QSize(side, side) || !image.hasAlphaChannel()) return 8;
        const QString name = QStringLiteral("client-%1.png").arg(side);
        if (!image.save(output.filePath(name), "PNG")) return 9;
        images.append(QJsonObject{{QStringLiteral("file"), name}, {QStringLiteral("size"), side}, {QStringLiteral("transparentCorner"), image.pixelColor(0, 0).alpha() == 0}});
    }
    const QByteArray result = QJsonDocument(QJsonObject{{QStringLiteral("qtVersion"), QString::fromLatin1(qVersion())}, {QStringLiteral("images"), images}}).toJson(QJsonDocument::Compact);
    std::fwrite(result.constData(), 1, size_t(result.size()), stdout);
    std::fputc('\n', stdout);
    return 0;
}
// 直接由 SVG 解码器按目标物理尺寸渲染，避免先生成小位图再放大。
int main(int argc, char **argv) {
    if (argc != 3 && argc != 6) return 2;
    const QString pluginRoot = QString::fromLocal8Bit(argv[2]);
    qputenv("QT_QPA_PLATFORM_PLUGIN_PATH", (pluginRoot + QStringLiteral("/platforms")).toLocal8Bit());
    QGuiApplication app(argc, argv);
    app.addLibraryPath(pluginRoot);
    if (argc == 6 && QString::fromLocal8Bit(argv[3]) == QStringLiteral("--app")) return renderApplicationIcon(QString::fromLocal8Bit(argv[4]), QString::fromLocal8Bit(argv[5]));
    const QDir root(QString::fromLocal8Bit(argv[1]));
    QJsonArray resources;
    for (const QString &directory : {QStringLiteral("icons"), QStringLiteral("controls")}) {
        QDirIterator entries(root.filePath(directory), {QStringLiteral("*.svg")}, QDir::Files, QDirIterator::Subdirectories);
        while (entries.hasNext()) {
            const QString sourcePath = entries.next();
            QFile source(sourcePath);
            if (!source.open(QIODevice::ReadOnly)) return 3;
            QXmlStreamReader xml(source.readAll());
            while (!xml.atEnd() && !xml.isStartElement()) xml.readNext();
            const auto attributes = xml.attributes();
            const int width = qRound(attributes.value(QStringLiteral("width")).toDouble());
            const int height = qRound(attributes.value(QStringLiteral("height")).toDouble());
            if (width < 1 || width > 96 || height < 1 || height > 96) {
                const QByteArray message = QStringLiteral("图标未声明有效的逻辑尺寸：%1\n").arg(sourcePath).toUtf8();
                std::fwrite(message.constData(), 1, size_t(message.size()), stderr);
                return 4;
            }
            QImageReader renderer(sourcePath, "svg");
            renderer.setScaledSize(QSize(width * 2, height * 2));
            const QImage image = renderer.read();
            if (image.isNull() || image.size() != QSize(width * 2, height * 2) || !image.hasAlphaChannel()) {
                const QByteArray message = QStringLiteral("无法按目标尺寸渲染图标：%1；%2\n").arg(sourcePath, renderer.errorString()).toUtf8();
                std::fwrite(message.constData(), 1, size_t(message.size()), stderr);
                return 5;
            }
            const QString outputPath = sourcePath.left(sourcePath.size() - 4) + QStringLiteral("@2x.png");
            if (!image.save(outputPath, "PNG")) return 6;
            resources.append(QJsonObject{
                {QStringLiteral("svg"), root.relativeFilePath(sourcePath)},
                {QStringLiteral("png"), root.relativeFilePath(outputPath)},
                {QStringLiteral("logicalSize"), QJsonArray{width, height}},
                {QStringLiteral("pixelSize"), QJsonArray{image.width(), image.height()}},
                {QStringLiteral("devicePixelRatio"), 2},
                {QStringLiteral("transparentBackground"), image.pixelColor(0, 0).alpha() == 0}
            });
        }
    }
    const QByteArray output = QJsonDocument(QJsonObject{
        {QStringLiteral("qtVersion"), QString::fromLatin1(qVersion())},
        {QStringLiteral("resources"), resources}
    }).toJson(QJsonDocument::Compact);
    std::fwrite(output.constData(), 1, size_t(output.size()), stdout);
    std::fputc('\n', stdout);
    return 0;
}
