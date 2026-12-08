#pragma once

#include <QtCore/QModelIndex>
#include <QtCore/QString>
#include <QtCore/QByteArray>

class QImage;

// 仅接受原树模型的真实用户索引，返回已存在且符合原生头像哈希的本地绝对路径。
// 不下载、不创建目录、不调用原生请求头像接口；不满足条件时返回空字符串。
// 可选摘要只用于区分同一路径的新旧照片，不修改原生头像属性。
QString nativeUserAvatarPath(const QModelIndex &index,QByteArray *digest=nullptr);

// 返回原客户端已经初始化的实际缓存目录；不初始化配置、不创建目录。
QString nativeAvatarCacheRoot();

// 只为已有图像生成原尺寸的高DPI抗锯齿圆角蒙版，不读取头像数据，不缩放或修改源图。
QImage antialiasedRoundedImage(const QImage &source,qreal logicalRadius,qreal devicePixelRatio);

// 仅在原圆角图像内部增加细玻璃边和轻内影，保持原照片中心、尺寸、透明轮廓与数据来源。
QImage antialiasedGlassImage(const QImage &source,qreal logicalRadius,qreal devicePixelRatio);
