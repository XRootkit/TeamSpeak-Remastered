#pragma once

#include <QtCore/QPoint>
#include <QtCore/QRectF>
#include <QtGui/QColor>
#include <QtGui/QImage>
#include <functional>

// 只描述材质图像，不持有控件、模型、窗口或用户配置。
struct FrostedRasterStyle {
    QColor tint{247,248,250};
    qreal tintOpacity=.82;
    qreal blurRadius=22;
    qreal saturation=.48;
    qreal contrast=.78;
    // 颗粒强度按最终八位色阶的均方根量化，零表示关闭。
    qreal grainStrength=2.0;
    qreal detailMix=.28;             // 四成尺度高斯在双尺度材质中的比例，零关闭细尺度。
    qreal luminanceAdaptation=.12;   // 色罩随底图低频亮度适应的强度。
    qreal vibrancy=.18;              // 受限的低彩度颜色增强，避免高饱和区域继续过艳。
    qreal edgeHighlight=.16;         // 原圆角内部的细白沿和轻厚度，不扩大成品范围。
    qreal cornerRadius=12;           // 逻辑像素，与原界面材质边界同源。
    qreal minimumLuminance=0;        // 混合后的低频亮度下限，零关闭，仅暗底向浅色材料提亮。
    QColor rimColor{219,219,219};    // 原圆角内的细环颜色，不向控件边界外扩张。
    qreal rimWidth=0;               // 逻辑像素宽度，零保持旧材质参考结果。
    qreal innerShadowOpacity=0;     // 原边界内向扩散的浅黑阴影，零关闭。
};

struct FrostedRasterInput {
    QImage backdrop;
    QRectF sampleRect;
    QSize targetPixelSize;
    qreal targetDpr=1;
    QPoint noiseOrigin;
    FrostedRasterStyle style;
    std::function<bool()> cancelled;
};

// 输入图的DPR表示采样密度；sampleRect为其中的逻辑坐标，周围可包含模糊采样边缘。
// 返回原生目标DPR的完整不透明材质，不模糊或缩放前景文字及图标。
QImage renderFrostedRaster(const FrostedRasterInput &input,QString *error=nullptr);
