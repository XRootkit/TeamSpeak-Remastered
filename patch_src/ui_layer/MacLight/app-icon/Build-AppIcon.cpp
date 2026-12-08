// 由 client.svg 生成各尺寸 PNG 与 client.ico（仅构建期使用，不随客户端运行）
// PNG 只写入 IHDR / IDAT / IEND 三个标准块，满足主程序图标资源工具的严格校验。
#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QStringList>
#include <QtCore/QtEndian>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtSvg/QSvgRenderer>
#include <cstdio>

static quint32 crcTable[256];
static void initCrc() {
    for (quint32 n = 0; n < 256; ++n) {
        quint32 c = n;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crcTable[n] = c;
    }
}
static quint32 crc(const QByteArray &data) {
    quint32 c = 0xFFFFFFFFu;
    for (unsigned char b : data) c = crcTable[(c ^ b) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}
static void be32(QByteArray &out, quint32 v) { char b[4]; qToBigEndian(v, b); out.append(b, 4); }
static void chunk(QByteArray &out, const char *type, const QByteArray &data) {
    be32(out, quint32(data.size()));
    QByteArray body(type, 4); body += data;
    out += body;
    be32(out, crc(body));
}

// 8 位 RGBA（颜色类型 6），每行过滤器 0，zlib 压缩
static QByteArray encodePng(const QImage &source) {
    const QImage image = source.convertToFormat(QImage::Format_RGBA8888);
    QByteArray raw;
    raw.reserve((image.width() * 4 + 1) * image.height());
    for (int y = 0; y < image.height(); ++y) {
        raw.append(char(0));
        raw.append(reinterpret_cast<const char *>(image.constScanLine(y)), image.width() * 4);
    }
    QByteArray png("\x89PNG\r\n\x1a\n", 8);
    QByteArray ihdr;
    be32(ihdr, quint32(image.width())); be32(ihdr, quint32(image.height()));
    ihdr.append(char(8)); ihdr.append(char(6)); ihdr.append(char(0)); ihdr.append(char(0)); ihdr.append(char(0));
    chunk(png, "IHDR", ihdr);
    chunk(png, "IDAT", qCompress(raw, 9).mid(4));   // qCompress 前 4 字节是长度前缀，其后为标准 zlib 流
    chunk(png, "IEND", QByteArray());
    return png;
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() < 3) { std::fprintf(stderr, "用法：Build-AppIcon <client.svg> <输出目录>\n"); return 2; }
    initCrc();
    QSvgRenderer svg(args[1]);
    if (!svg.isValid()) { std::fprintf(stderr, "SVG 无效\n"); return 3; }
    const QList<int> sizes{16, 20, 24, 32, 40, 48, 64, 128, 256};
    QList<QByteArray> frames;
    for (int size : sizes) {
        QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        svg.render(&painter, QRectF(0, 0, size, size));
        painter.end();
        const QByteArray png = encodePng(image);
        QFile file(args[2] + QStringLiteral("/client-%1.png").arg(size));
        if (!file.open(QIODevice::WriteOnly) || file.write(png) != png.size()) return 4;
        frames.append(png);
    }
    // ICO：目录项连续排列，图像数据紧随其后
    QByteArray ico;
    auto le16 = [&ico](quint16 v) { char b[2]; qToLittleEndian(v, b); ico.append(b, 2); };
    auto le32 = [&ico](quint32 v) { char b[4]; qToLittleEndian(v, b); ico.append(b, 4); };
    le16(0); le16(1); le16(quint16(frames.size()));
    quint32 offset = 6 + 16 * frames.size();
    for (int i = 0; i < frames.size(); ++i) {
        const int size = sizes[i];
        ico.append(char(size >= 256 ? 0 : size)); ico.append(char(size >= 256 ? 0 : size));
        ico.append(char(0)); ico.append(char(0));
        le16(1); le16(32); le32(quint32(frames[i].size())); le32(offset);
        offset += quint32(frames[i].size());
    }
    for (const QByteArray &frame : frames) ico += frame;
    QFile out(args[2] + QStringLiteral("/client.ico"));
    if (!out.open(QIODevice::WriteOnly) || out.write(ico) != ico.size()) return 5;
    std::printf("ICO %d bytes, %d frames\n", int(ico.size()), int(frames.size()));
    return 0;
}
