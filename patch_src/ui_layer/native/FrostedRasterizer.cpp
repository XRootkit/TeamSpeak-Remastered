#include "FrostedRasterizer.h"

#include <QtCore/QtMath>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <new>
#include <utility>
#include <vector>

namespace {
constexpr qint64 MaxPixels=32*1024*1024;
constexpr qint64 MaxCacheFloats=64*1024*1024;
constexpr int MaxEdge=16384,MaxKernelRadius=4096;

bool finiteRect(const QRectF &r) {
    return std::isfinite(r.left()) && std::isfinite(r.top()) && std::isfinite(r.width())
        && std::isfinite(r.height()) && std::isfinite(r.right()) && std::isfinite(r.bottom()) && !r.isEmpty();
}
qreal grainAt(int x,int y,const QPoint &origin) {
    quint32 value=(quint32(x)+quint32(origin.x()))*0x9e3779b9u;
    value^=(quint32(y)+quint32(origin.y()))*0x85ebca6bu;
    value^=0x6d2b79f5u;value^=value>>16;value*=0x7feb352du;value^=value>>15;value*=0x846ca68bu;value^=value>>16;
    return (qreal(value&0xffffu)/65535.0)*2-1;
}
qreal fineGrain(int x,int y,const QPoint &origin) {
    // 高通后的细颗粒均方根为一，强度因此可直接按最终八位色阶设置。
    // 锚定物理像素坐标，不随缓存刷新随机闪动，也不依赖静态噪点贴图。
    return (1.25*grainAt(x,y,origin)-.25*grainAt(x-1,y,origin)-.25*grainAt(x,y-1,origin))/.75;
}
struct GaussianBand {
    int radius=0,rowSlots=0,firstId=-1,secondId=-1;
    std::vector<double> kernel,accumulator;
    std::vector<float> horizontal,firstRow,secondRow;
    std::vector<int> rowIds;
};
}

QImage renderFrostedRaster(const FrostedRasterInput &input,QString *error) {
    if(error) error->clear();
    const auto fail=[error](const QString &message) { if(error) *error=message;return QImage(); };
    const auto cancelled=[&input]() { return input.cancelled && input.cancelled(); };
    const auto &style=input.style;
    const qreal sourceDpr=input.backdrop.devicePixelRatioF();
    const int width=input.targetPixelSize.width(),height=input.targetPixelSize.height();
    if(input.backdrop.isNull() || input.backdrop.width()>MaxEdge || input.backdrop.height()>MaxEdge
        || qint64(input.backdrop.width())*input.backdrop.height()>MaxPixels || width<=0 || height<=0
        || width>MaxEdge || height>MaxEdge || qint64(width)*height>MaxPixels)
        return fail(QStringLiteral("材质底图或目标尺寸无效或超出绘制上限。"));
    if(!finiteRect(input.sampleRect) || !std::isfinite(sourceDpr) || sourceDpr<=0 || sourceDpr>16
        || !std::isfinite(input.targetDpr) || input.targetDpr<=0 || input.targetDpr>16
        || !style.tint.isValid() || !std::isfinite(style.tintOpacity) || style.tintOpacity<0 || style.tintOpacity>1
        || !std::isfinite(style.blurRadius) || style.blurRadius<0 || style.blurRadius>256
        || !std::isfinite(style.saturation) || style.saturation<0 || style.saturation>2
        || !std::isfinite(style.contrast) || style.contrast<0 || style.contrast>2
        || !std::isfinite(style.grainStrength) || style.grainStrength<0 || style.grainStrength>8
        || !std::isfinite(style.detailMix) || style.detailMix<0 || style.detailMix>1
        || !std::isfinite(style.luminanceAdaptation) || style.luminanceAdaptation<0 || style.luminanceAdaptation>1
        || !std::isfinite(style.vibrancy) || style.vibrancy<0 || style.vibrancy>1
        || !std::isfinite(style.edgeHighlight) || style.edgeHighlight<0 || style.edgeHighlight>1
        || !std::isfinite(style.cornerRadius) || style.cornerRadius<0 || style.cornerRadius>256
        || !std::isfinite(style.minimumLuminance) || style.minimumLuminance<0 || style.minimumLuminance>230
        || !style.rimColor.isValid() || !std::isfinite(style.rimWidth) || style.rimWidth<0 || style.rimWidth>8
        || !std::isfinite(style.innerShadowOpacity) || style.innerShadowOpacity<0 || style.innerShadowOpacity>1)
        return fail(QStringLiteral("材质采样坐标、缩放或样式参数无效。"));
    if(cancelled()) return fail(QStringLiteral("材质生成已取消。"));

    try {
        const QImage source=input.backdrop.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if(source.isNull()) return fail(QStringLiteral("无法准备材质采样图像。"));
        // 最大高斯尺度仍为原逻辑半径，沿用调用端的四倍半径采样边缘。
        const qreal sigma=style.blurRadius*sourceDpr;
        const qreal radiusValue=std::ceil(sigma*4);
        if(!std::isfinite(radiusValue) || radiusValue>MaxKernelRadius)
            return fail(QStringLiteral("材质高斯核超出计算上限。"));
        const bool detailed=style.detailMix>0 && sigma>0;
        GaussianBand broad,fine;
        const auto prepareKernel=[&](GaussianBand &band,qreal bandSigma) {
            band.radius=bandSigma>0 ? int(std::ceil(bandSigma*4)) : 0;
            band.rowSlots=qMin(source.height(),2*band.radius+1);
            band.kernel.assign(size_t(2*band.radius+1),1.0);
            if(!band.radius) return;
            double sum=0;
            for(int k=-band.radius;k<=band.radius;++k) {
                const double ratio=double(k)/bandSigma,value=std::exp(-.5*ratio*ratio);
                band.kernel[size_t(k+band.radius)]=value;sum+=value;
            }
            for(double &value:band.kernel) value/=sum;
        };
        prepareKernel(broad,sigma);if(detailed) prepareKernel(fine,sigma*.4);

        const qreal originX=input.sampleRect.left()*sourceDpr-.5,originY=input.sampleRect.top()*sourceDpr-.5;
        const qreal stepX=input.sampleRect.width()*sourceDpr/width,stepY=input.sampleRect.height()*sourceDpr/height;
        if(!std::isfinite(originX) || !std::isfinite(originY) || !std::isfinite(stepX) || !std::isfinite(stepY)
            || !std::isfinite(originX+(width-.5)*stepX) || !std::isfinite(originY+(height-.5)*stepY))
            return fail(QStringLiteral("材质采样坐标换算超出范围。"));
        const auto coordinate=[](qreal value,int edge) { return qBound<qreal>(0,value,edge-1); };
        const qreal firstX=coordinate(originX+.5*stepX,source.width()),lastX=coordinate(originX+(width-.5)*stepX,source.width());
        const int firstColumn=qFloor(firstX),lastColumn=qMin(source.width()-1,qFloor(lastX)+1);
        const int sampleWidth=lastColumn-firstColumn+1,stride=sampleWidth*3;
        const qint64 cachedRows=broad.rowSlots+(detailed ? fine.rowSlots : 0);
        if(cachedRows*stride>MaxCacheFloats) return fail(QStringLiteral("材质采样缓存超出内存上限。"));
        const auto allocate=[&](GaussianBand &band) {
            band.horizontal.resize(size_t(band.rowSlots)*stride);band.rowIds.assign(size_t(band.rowSlots),-1);
            band.accumulator.resize(size_t(stride));band.firstRow.resize(size_t(stride));band.secondRow.resize(size_t(stride));
        };
        allocate(broad);if(detailed) allocate(fine);
        std::vector<float> sourceRow(size_t(source.width())*3);
        const auto horizontalRow=[&](GaussianBand &band,int row)->const float * {
            const int slot=row%band.rowSlots;float *out=band.horizontal.data()+size_t(slot)*stride;
            if(band.rowIds[size_t(slot)]==row) return out;
            if(cancelled()) return nullptr;
            const auto *pixels=reinterpret_cast<const QRgb *>(source.constScanLine(row));
            for(int x=0;x<source.width();++x) {
                const int alpha=qAlpha(pixels[x]);const qreal uncovered=(255-alpha)/255.0;
                // 透明输入先合成中性底，双尺度卷积不会把透明边缘变成黑晕。
                sourceRow[size_t(x)*3]=float(qMin(alpha,qRed(pixels[x]))+241*uncovered);
                sourceRow[size_t(x)*3+1]=float(qMin(alpha,qGreen(pixels[x]))+242*uncovered);
                sourceRow[size_t(x)*3+2]=float(qMin(alpha,qBlue(pixels[x]))+244*uncovered);
            }
            for(int x=firstColumn;x<=lastColumn;++x) {
                if(((x-firstColumn)&63)==0 && cancelled()) return nullptr;
                double red=sourceRow[size_t(x)*3]*band.kernel[size_t(band.radius)];
                double green=sourceRow[size_t(x)*3+1]*band.kernel[size_t(band.radius)];
                double blue=sourceRow[size_t(x)*3+2]*band.kernel[size_t(band.radius)];
                for(int k=1;k<=band.radius;++k) {
                    const size_t left=size_t(qMax(0,x-k))*3,right=size_t(qMin(source.width()-1,x+k))*3;
                    const double weight=band.kernel[size_t(band.radius+k)];
                    red+=(sourceRow[left]+sourceRow[right])*weight;
                    green+=(sourceRow[left+1]+sourceRow[right+1])*weight;
                    blue+=(sourceRow[left+2]+sourceRow[right+2])*weight;
                }
                const size_t at=size_t(x-firstColumn)*3;out[at]=float(red);out[at+1]=float(green);out[at+2]=float(blue);
            }
            band.rowIds[size_t(slot)]=row;return out;
        };
        const auto verticalRow=[&](GaussianBand &band,int row,std::vector<float> &out)->bool {
            std::fill(band.accumulator.begin(),band.accumulator.end(),0.0);
            for(int k=-band.radius;k<=band.radius;++k) {
                if(((k+band.radius)&15)==0 && cancelled()) return false;
                const float *line=horizontalRow(band,qBound(0,row+k,source.height()-1));if(!line) return false;
                const double weight=band.kernel[size_t(k+band.radius)];
                for(int i=0;i<stride;++i) band.accumulator[size_t(i)]+=line[i]*weight;
            }
            for(int i=0;i<stride;++i) out[size_t(i)]=float(band.accumulator[size_t(i)]);
            return true;
        };
        const auto prepareRows=[&](GaussianBand &band,int top,int bottom)->bool {
            if(band.firstId!=top && band.secondId==top) { band.firstRow.swap(band.secondRow);std::swap(band.firstId,band.secondId); }
            if(band.firstId!=top) { if(!verticalRow(band,top,band.firstRow)) return false;band.firstId=top; }
            if(bottom!=top && band.secondId!=bottom) { if(!verticalRow(band,bottom,band.secondRow)) return false;band.secondId=bottom; }
            return true;
        };
        struct Column { int first,second;float mix; };
        std::vector<Column> columns(static_cast<size_t>(width));
        for(int x=0;x<width;++x) {
            const qreal at=coordinate(originX+(x+.5)*stepX,source.width());const int left=qFloor(at);
            columns[size_t(x)]={left-firstColumn,qMin(source.width()-1,left+1)-firstColumn,float(at-left)};
        }
        QImage result(input.targetPixelSize,QImage::Format_ARGB32_Premultiplied);
        if(result.isNull()) return fail(QStringLiteral("无法分配材质成品图像。"));
        result.setDevicePixelRatio(input.targetDpr);
        const qreal tint=style.tintOpacity*style.tint.alphaF(),logicalWidth=input.sampleRect.width(),logicalHeight=input.sampleRect.height();
        const qreal corner=qMin(style.cornerRadius,qMin(logicalWidth,logicalHeight)/2);
        const int colors[3]={style.tint.red(),style.tint.green(),style.tint.blue()};
        for(int y=0;y<height;++y) {
            if(cancelled()) return fail(QStringLiteral("材质生成已取消。"));
            const qreal at=coordinate(originY+(y+.5)*stepY,source.height());const int top=qFloor(at),bottom=qMin(source.height()-1,top+1);
            if(!prepareRows(broad,top,bottom) || (detailed && !prepareRows(fine,top,bottom))) return fail(QStringLiteral("材质生成已取消。"));
            const qreal fy=at-top,logicalY=(y+.5)/height*logicalHeight;
            auto *output=reinterpret_cast<QRgb *>(result.scanLine(y));
            for(int x=0;x<width;++x) {
                const auto &column=columns[size_t(x)];qreal broadRgb[3],rgb[3];
                const auto interpolate=[&](const GaussianBand &band,int channel) {
                    const auto &lower=bottom==top ? band.firstRow : band.secondRow;
                    const qreal upper=band.firstRow[size_t(column.first)*3+channel]*(1-column.mix)+band.firstRow[size_t(column.second)*3+channel]*column.mix;
                    const qreal below=lower[size_t(column.first)*3+channel]*(1-column.mix)+lower[size_t(column.second)*3+channel]*column.mix;
                    return upper*(1-fy)+below*fy;
                };
                for(int channel=0;channel<3;++channel) {
                    broadRgb[channel]=interpolate(broad,channel);
                    rgb[channel]=detailed ? broadRgb[channel]*(1-style.detailMix)+interpolate(fine,channel)*style.detailMix : broadRgb[channel];
                }
                const qreal luminance=.2126*rgb[0]+.7152*rgb[1]+.0722*rgb[2];
                const qreal ambient=.2126*broadRgb[0]+.7152*broadRgb[1]+.0722*broadRgb[2];
                const qreal chroma=qMax(rgb[0],qMax(rgb[1],rgb[2]))-qMin(rgb[0],qMin(rgb[1],rgb[2]));
                const qreal saturation=style.saturation+style.vibrancy*(1-qMin<qreal>(1,chroma/110))*.5;
                // 色罩随局部低频亮度轻微变化，保留材料厚度而不把所有区域洗成同一块白色。
                const qreal adapted=qBound<qreal>(-24,(ambient-155)*style.luminanceAdaptation*.9,16);
                qreal whiteEdge=0,darkEdge=0,rimCoverage=0,innerShade=0;
                if(style.edgeHighlight>0 || style.rimWidth>0 || style.innerShadowOpacity>0) {
                    const qreal logicalX=(x+.5)/width*logicalWidth;
                    const qreal dx=std::abs(logicalX-logicalWidth/2)-(logicalWidth/2-corner);
                    const qreal dy=std::abs(logicalY-logicalHeight/2)-(logicalHeight/2-corner);
                    const qreal distance=corner-std::hypot(qMax<qreal>(0,dx),qMax<qreal>(0,dy))-qMin<qreal>(0,qMax(dx,dy));
                    if(distance>=0 && distance<4) {
                        const qreal upper=1-logicalY/logicalHeight;
                        const qreal light=(distance-.65)/.55,shade=(distance-1.65)/.8;
                        whiteEdge=std::exp(-.5*light*light)*style.edgeHighlight*(.72+.28*upper);
                        darkEdge=std::exp(-.5*shade*shade)*style.edgeHighlight*.12*(1-upper);
                    }
                    // 用原边界内线带的两条覆盖曲线之差抗锯齿，不向外增加线宽或成品尺寸。
                    const qreal footprint=qMax<qreal>(1e-12,qMax(logicalWidth/width,logicalHeight/height));
                    if(style.rimWidth>0) {
                        const qreal outer=qBound<qreal>(0,distance/footprint+.5,1);
                        const qreal inner=qBound<qreal>(0,(distance-style.rimWidth)/footprint+.5,1);
                        rimCoverage=(outer-inner)*style.rimColor.alphaF();
                    }
                    if(distance>=0) {
                        if(style.innerShadowOpacity>0 && distance<6)
                            innerShade=style.innerShadowOpacity*std::exp(-.5*(distance/1.5)*(distance/1.5));
                    }
                }
                const qreal noise=style.grainStrength>0 ? fineGrain(x,y,input.noiseOrigin)*style.grainStrength : 0;
                qreal prepared[3],localTint[3];
                for(int channel=0;channel<3;++channel) {
                    qreal value=luminance+(rgb[channel]-luminance)*saturation;
                    value=(value-127.5)*style.contrast+127.5;
                    localTint[channel]=qBound<qreal>(0,colors[channel]+adapted,255);
                    prepared[channel]=value*(1-tint)+localTint[channel]*tint;
                }
                if(style.minimumLuminance>0) {
                    // 高饱和度会产生超出RGB范围的通道；先按最终可显示色域估算低频亮度，
                    // 避免先提亮、再截断绿色等高通道后重新跌破目标下限。
                    qreal broadPrepared[3];
                    for(int channel=0;channel<3;++channel) {
                        const qreal colored=ambient+(broadRgb[channel]-ambient)*saturation;
                        broadPrepared[channel]=qBound<qreal>(0,((colored-127.5)*style.contrast+127.5)*(1-tint)+localTint[channel]*tint,255);
                    }
                    const qreal lowFrequency=.2126*broadPrepared[0]+.7152*broadPrepared[1]+.0722*broadPrepared[2];
                    if(lowFrequency<style.minimumLuminance) {
                        // 只抬升暗区的低频底，双尺度形成的细节与颜色仍随同一系数透出。
                        // 深灰tint也使用可达下限的F2F2F7中性浅底，只作用于真正偏暗的区域。
                        qreal lightTint[3];
                        const int neutral[3]={242,242,247};
                        for(int channel=0;channel<3;++channel) lightTint[channel]=qMax<qreal>(colors[channel],neutral[channel]);
                        const qreal lightLuminance=.2126*lightTint[0]+.7152*lightTint[1]+.0722*lightTint[2];
                        const qreal lift=qBound<qreal>(0,(style.minimumLuminance-lowFrequency)/(lightLuminance-lowFrequency),1);
                        for(int channel=0;channel<3;++channel)
                            prepared[channel]=qBound<qreal>(0,prepared[channel],255)*(1-lift)+lightTint[channel]*lift;
                    }
                }
                int finished[3];
                const int rim[3]={style.rimColor.red(),style.rimColor.green(),style.rimColor.blue()};
                for(int channel=0;channel<3;++channel) {
                    qreal value=prepared[channel]*(1-darkEdge)+(255-prepared[channel])*whiteEdge+noise;
                    value=value*(1-innerShade)+40*innerShade;
                    value=value*(1-rimCoverage)+rim[channel]*rimCoverage;
                    finished[channel]=qBound(0,qRound(value),255);
                }
                output[x]=qRgba(finished[0],finished[1],finished[2],255);
            }
        }
        return result;
    } catch(const std::bad_alloc &) { return fail(QStringLiteral("材质计算内存不足。")); }
}
