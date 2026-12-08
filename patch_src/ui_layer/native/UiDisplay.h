#pragma once

#include <QtCore/QString>

// 独立显示层：只调整已确认属于本机客户端的界面临时文本。
namespace MacLightDisplay {
bool installSelfVersion(const QString &version);
void restoreSelfVersion();
}
