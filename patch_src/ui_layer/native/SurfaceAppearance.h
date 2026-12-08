#pragma once

#include <QtCore/QString>

class QWidget;
class QJsonObject;

// 只读取主题文字、细边、accent 与选区透明度；菜单、下拉和旧委托共用同一颜色。
void configureSurfaceSelectionAppearance(const QJsonObject &theme);
// 原菜单和工具栏面板共用主题文字、细边与选区颜色，不改尺寸或选择行为。
QString resolveSurfaceThemeStyles(const QString &style);
// 主题或强调色变化后，按新色板重建已挂载控件的表面样式。
void refreshSurfaceTheme();

// 注册原菜单、原工具提示与聊天输入框的纯绘制层；不改变内容、尺寸或输入处理。
// 标准与自绘工具提示、菜单和原下拉面板使用不透明背景与原生圆角区域，不额外创建阴影窗口。
// 通用弹层保留原字体、子控件位置和内容，不套用标准提示框专用内边距。
// 通用列表的旧 QItemDelegate 仅补悬停底色；原绘制、编辑、事件与模型保持原实现。
bool installSurfaceAppearance();

// 供工具栏原生小面板复用同一不透明圆角表面，不创建替代面板。
bool applyRoundedPopupSurface(QWidget *popup, double radius = 12.0);
void removeRoundedPopupSurface(QWidget *popup);
