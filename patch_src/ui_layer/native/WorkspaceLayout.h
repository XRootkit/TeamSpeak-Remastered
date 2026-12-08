#pragma once

#include <QtCore/QJsonObject>
#include <functional>

class QIcon;
class QMainWindow;
class QString;

// B 方案三栏工作区：服务器竖栏 | 频道侧栏 | 聊天 | 资料栏。
// 只移动原控件的位置，原控件、文档、信号与动作全部保留。
using WorkspaceIconProvider = std::function<QIcon(const QString &role)>;
// 根据频道树条目的原状态图标识别用户状态角色（PLAYER_ON 等）；非用户条目返回空
using WorkspaceStateResolver = std::function<QString(const QIcon &icon)>;
void applyWorkspaceLayout(QMainWindow *window, const QJsonObject &configuration, const WorkspaceIconProvider &icons,
    const WorkspaceStateResolver &states);
