#pragma once

#include <QtCore/QPointF>
#include <QtCore/QRect>
#include <QtCore/QString>
#include <QtGui/QColor>
#include <QtGui/QImage>
#include <QtGui/QRegion>

// 所有尺寸都为已按原窗口 DPR 换算的设备像素，不读取窗口、桌面、照片或系统设置。
struct ShadowRasterInput {
    QSize pixelSize;
    QRect bodyBounds;
    QRegion bodyRegion;
    QColor color{36,51,67};
    qreal strength=.10;
    qreal radiusPixels=12;
    qreal spreadPixels=12;
    qreal cornerPixels=8;
    QPointF offsetPixels{0,3};
};

struct ShadowRasterResult {
    QImage image;
    QString error;
    int nonZeroPixels=0;
    int maximumAlpha=0;
    bool valid() const { return error.isEmpty() && !image.isNull(); }
};

// 纯 CPU 绘制，输出可独立检查、保存或交给任意上传后端；不依赖 Qt Widgets 或原生窗口。
ShadowRasterResult rasterizeShadow(const ShadowRasterInput &input);
