#pragma once

#include <functional>
#include <QtCore/QString>
#include <QtCore/QStringList>

class QWidget;

enum class ConfigImportSourceKind { ConfigurationDirectory, ClientDirectory };

struct ConfigImportSourceDetection {
    QString selectedDirectory;
    QStringList candidateDirectories;
    QStringList rejectedCandidates;
    QString currentDirectory;
    QString error;
};

// 只检查使用者选择的资料目录或旧客户端的固定标准位置，不递归搜索磁盘。
// 数据库完整结构和 WAL 仍由确认后的原导入任务在私有副本中核验。
ConfigImportSourceDetection detectConfigImportSources(const QString &directory, ConfigImportSourceKind kind, const QString &targetDirectory = QString());

// 仅检查当前用户的标准位置与客户端 config 子目录，不递归扫描或创建配置。
ConfigImportSourceDetection detectStandardConfigImportSources();

// 优先读取原生配置根；无自定义配置选择时允许使用既有默认规则，不创建目录。
QString activeConfigDirectory(QString *error = nullptr);

// 用户确认后才准备外部导入任务；回调必须触发已经核实的原生退出动作。
// firstRun：全新客户端同意许可协议后的首次引导，按钮显示“跳过”，并挡在后续登录/昵称窗口之前。
void showConfigImportDialog(QWidget *parent, const std::function<void()> &requestNativeExit, bool firstRun = false);
