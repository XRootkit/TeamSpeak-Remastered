#include "ShadowRasterizer.h"

#include <QtCore/QtMath>
#include <cmath>

ShadowRasterResult rasterizeShadow(const ShadowRasterInput &input) {
    ShadowRasterResult result;
    const int width=input.pixelSize.width(),height=input.pixelSize.height();
    const QRect imageBounds(QPoint(),input.pixelSize);
    if(width<=0 || height<=0 || width>16384 || height>16384 || qint64(width)*height>32*1024*1024) {
        result.error=QStringLiteral("阴影图像尺寸无效或超出绘制上限。");return result;
    }
    if(input.bodyBounds.isEmpty() || !imageBounds.contains(input.bodyBounds) || input.bodyRegion.isEmpty()) {
        result.error=QStringLiteral("阴影主体区域无效。");return result;
    }
    const QRegion body=input.bodyRegion.intersected(imageBounds);
    if(body.isEmpty()) { result.error=QStringLiteral("阴影主体区域没有可用的图像交集。");return result; }
    if(!input.color.isValid() || !std::isfinite(input.strength) || input.strength<0 || input.strength>1
        || !std::isfinite(input.radiusPixels) || input.radiusPixels<=0
        || !std::isfinite(input.spreadPixels) || input.spreadPixels<0
        || !std::isfinite(input.cornerPixels) || input.cornerPixels<0
        || !std::isfinite(input.offsetPixels.x()) || !std::isfinite(input.offsetPixels.y())) {
        result.error=QStringLiteral("阴影颜色或绘制参数无效。");return result;
    }
    result.image=QImage(input.pixelSize,QImage::Format_ARGB32_Premultiplied);
    if(result.image.isNull()) { result.error=QStringLiteral("无法分配阴影图像内存。");return result; }
    result.image.fill(0);
    const qreal bodyWidth=input.bodyBounds.width(),bodyHeight=input.bodyBounds.height();
    const qreal corner=qMin(input.cornerPixels,qMin(bodyWidth,bodyHeight)/2);
    const qreal sigma=qMax<qreal>(.5,input.radiusPixels/3);
    const qreal cx=input.bodyBounds.x()+bodyWidth/2+input.offsetPixels.x();
    const qreal cy=input.bodyBounds.y()+bodyHeight/2+input.offsetPixels.y();
    const qreal halfX=bodyWidth/2-corner,halfY=bodyHeight/2-corner;
    // 延续已确认的 SDF/erfc 外影公式。仅画阴影，主体和最外行列始终保持完整 ARGB 零值。
    for(int y=1;y<height-1;++y) {
        auto *line=reinterpret_cast<QRgb *>(result.image.scanLine(y));
        for(int x=1;x<width-1;++x) {
            if(body.contains(QPoint(x,y))) continue;
            const qreal dx=qAbs(x+.5-cx)-halfX,dy=qAbs(y+.5-cy)-halfY;
            const qreal distance=std::hypot(qMax<qreal>(0,dx),qMax<qreal>(0,dy))+qMin<qreal>(0,qMax(dx,dy))-corner;
            if(distance>input.spreadPixels) continue;
            const int alpha=qBound(0,qRound(input.strength*255*.5*std::erfc(distance/(std::sqrt(2.0)*sigma))),255);
            if(!alpha) continue;
            const int red=(input.color.red()*alpha+127)/255,green=(input.color.green()*alpha+127)/255,blue=(input.color.blue()*alpha+127)/255;
            line[x]=qRgba(red,green,blue,alpha);
            ++result.nonZeroPixels;result.maximumAlpha=qMax(result.maximumAlpha,alpha);
        }
    }
    return result;
}
