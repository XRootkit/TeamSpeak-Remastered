// 把 16 网格 SVG 渲染成 @2x PNG（32×32），供图标包与原生配套素材使用
// 用法：Render-IconPng.exe <输入.svg> <输出.png> [像素边长，默认 32]
#include <QtCore/QCoreApplication>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtSvg/QSvgRenderer>
#include <cstdio>

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    if (argc < 3) { std::fputs("参数不足\n", stderr); return 2; }
    const int side = argc > 3 ? QString::fromLocal8Bit(argv[3]).toInt() : 32;
    QSvgRenderer renderer(QString::fromLocal8Bit(argv[1]));
    if (!renderer.isValid() || side < 8 || side > 512) { std::fputs("SVG 无效\n", stderr); return 3; }
    QImage image(side, side, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        renderer.render(&painter, QRectF(0, 0, side, side));
    }
    return image.save(QString::fromLocal8Bit(argv[2]), "PNG") ? 0 : 4;
}
