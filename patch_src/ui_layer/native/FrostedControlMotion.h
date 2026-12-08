#pragma once

#include <QtGui/QImage>

class QWidget;

// 只观察原按钮和组合框的显示状态，原动作、焦点、几何和参数均由原控件处理。
bool installFrostedControlMotion(QWidget *control);
// 空指针表示卸载本层全部自有控制动画，不删除任何原控件或外部绘制效果。
void removeFrostedControlMotion(QWidget *control=nullptr);
bool frostedControlMotionSamplingActive();
// 菜单与普通控件复用同一预乘加权，避免普通透明叠加把不变文字暂时冲淡。
QImage frostedCrossfadeFrame(const QImage &before,const QImage &after,qreal progress);
