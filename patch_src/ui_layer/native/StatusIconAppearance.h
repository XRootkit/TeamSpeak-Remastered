#pragma once

#include <functional>
#include <QtCore/QString>
#include <QtGui/QIcon>

class QWidget;

using StatusIconRoleResolver = std::function<QString(const QIcon &)>;
using StatusIconFactory = std::function<QIcon(const QString &)>;

// 只接收客户端已经选择的图标角色；不读取或改变任何音频、权限和连接状态。
void installStatusIconAppearance(QWidget *mainWindow, const QIcon &fallback,
                                 StatusIconRoleResolver resolveRole, StatusIconFactory makeIcon);
QIcon statusWindowIcon(const QIcon &fallback);
void stopStatusIconAppearance();
