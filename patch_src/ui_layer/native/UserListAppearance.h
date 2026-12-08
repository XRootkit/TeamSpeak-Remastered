#pragma once
#include <QtCore/QString>
#include <QtGui/QIcon>
#include <functional>

class QTreeView;
// 回调只识别客户端已经选定的图标，不重新计算语音、在线或静音状态。
using UserStatusResolver=std::function<QString(const QIcon &)>;
using UserStatusIcon=std::function<QIcon(const QString &)>;
void installUserListAppearance(QTreeView *view,UserStatusResolver resolver,UserStatusIcon icon);
