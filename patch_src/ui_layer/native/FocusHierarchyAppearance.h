#pragma once

#include <QtCore/QJsonObject>
#include <QtGui/QColor>
#include <QtGui/QImage>

class QWidget;

// 只读取独立主题中的 focusHierarchy 节，不改变原激活、模态、输入或窗口透明度。
bool installFocusHierarchyAppearance(const QJsonObject &settings);
void removeFocusHierarchyAppearance();

// 原标题栏绘制层读取同一份已缓存色罩；未安装或退出时返回透明色。
QColor focusHierarchyWindowVeil(QWidget *window);

// 返回独立 CPU 绘制模块的原图，与上传源相同；不读取窗口、桌面或 DIB。
QImage focusHierarchyShadowImage(QWidget *window);
