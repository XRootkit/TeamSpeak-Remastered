#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QRectF>
#include <QtGui/QImage>

class QWidget;
class QPainter;

enum class FrostedRole { Content,Panel,Chrome,Dialog,Menu,ToolTip,Input };

// 只处理应用内采样、材质缓存和原生DPR底板，不读取桌面，不改变原生控件功能。
bool installFrostedMaterial(const QJsonObject &theme);
void removeFrostedMaterial();
bool frostedMaterialEnabled();
void attachFrostedSurface(QWidget *surface,FrostedRole role,QWidget *sourceOwner=nullptr);
void detachFrostedSurface(QWidget *surface);
void setFrostedSurfaceBounds(QWidget *surface,const QRectF &logicalBounds);
void invalidateFrostedSource(QWidget *source=nullptr);

// 绘制期间仅使用已提交底板，不在Paint事件内抓取或递归绘制其他控件。
bool paintFrostedMaterial(QPainter &painter,QWidget *surface,const QRectF &clip);
QImage frostedMaterialImage(QWidget *surface);
QRectF frostedMaterialBounds(QWidget *surface);
FrostedRole frostedMaterialRole(QWidget *surface);
bool frostedSamplingActive();

// 动效只读应用内底图及原生控件前景，不访问桌面合成接口。
QImage frostedUnderlyingImage(QWidget *surface);
