#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QRect>
#include <QtGui/QImage>
#include <functional>

class QWidget;

// 动效只处理原控件的展示图像，不改变原几何、窗口透明度、动作、焦点或关闭时序。
bool installFrostedMotion(const QJsonObject &theme);
void removeFrostedMotion();
bool attachFrostedMotion(QWidget *surface,qreal cornerRadius=8);
void detachFrostedMotion(QWidget *surface);
qreal frostedMotionProgress(QWidget *surface);
bool frostedMotionSamplingActive();
// 浮层与普通控件共用主题中的无回弹贝塞尔曲线，仅用于视觉进度。
qreal frostedMotionEasedProgress(qreal progress);

// 仅供主窗口原生系统命令边界使用：返回纯视觉快照令牌，不等待动画或修改原动作。
// 完成端只接收令牌，关闭销毁后不再要求调用方访问原 QWidget。
// Qt 延迟投递关闭时只观察其最终隐显结果，不补发关闭命令，也不延迟退出。
quint64 prepareFrostedWindowTransition(QWidget *window,quint32 systemCommand);
void completeFrostedWindowTransition(quint64 token);

// 可选的原非客户区绘制回调；返回实际设备像素图及其屏幕物理矩形，不允许读取桌面。
// 未提供时，关闭尾段仅显示原客户区；原标题栏和外部阴影不会被冒充为已捕获。
using FrostedMotionFrameProvider=std::function<QImage(QWidget *,QRect *nativeBounds)>;
void setFrostedMotionFrameProvider(const FrostedMotionFrameProvider &provider);
