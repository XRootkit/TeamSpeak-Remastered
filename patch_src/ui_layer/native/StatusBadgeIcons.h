#pragma once

#include <QtGui/QIcon>
#include <QtCore/QString>

// 任务栏与托盘状态图标（黑三底图 + 右下角状态角标），任意尺寸矢量绘制。
// role 为原客户端托盘状态角色（PLAYER_ON 等）；空或无法识别时返回“未连接”图标。
QIcon statusBadgeIcon(const QString &role);
