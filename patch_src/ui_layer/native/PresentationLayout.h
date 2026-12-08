#pragma once
#include <QtCore/QJsonObject>
class QMainWindow;
class QWidget;
// 仅重排原有容器的留白、初始比例和响应式尺寸，不替换控件、模型或原生动作。
void applyPresentationLayout(QMainWindow *window, const QJsonObject &configuration);
// 在首次显示、尺寸或屏幕密度变化后收敛窗口位置，不接管拖动与原生窗口命令。
void fitPresentationWindow(QWidget *window);
