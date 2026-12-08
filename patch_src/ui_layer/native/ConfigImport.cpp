#include "ConfigImport.h"
#include "ThemeEngine.h"
#include "NativeAvatar.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtGui/QCloseEvent>
#include <QtGui/QKeyEvent>
#include <QtGui/QScreen>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QFrame>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QStyle>
#include <QtWidgets/QVBoxLayout>
#include <windows.h>
#include <sddl.h>

namespace {
QPointer<QDialog> importDialog;
QPointer<QDialog> importProgress;

QString nativePath(const QString &path) { return QDir::toNativeSeparators(path); }
QString finalDirectory(const QString &path, QString *error) {
    const QString absolute = nativePath(QFileInfo(path).absoluteFilePath());
    if (absolute.size() < 4 || absolute.size() > 220 || !absolute.at(0).isLetter()
        || absolute.mid(1, 2) != QStringLiteral(":\\")) {
        if (error) *error = QStringLiteral("请选择已存在的本地配置目录；不能选择磁盘根目录、网络目录或过长路径。");
        return {};
    }
    QString current = absolute;
    for (;;) {
        const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(current.utf16()));
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
            || (current == absolute && !(attributes & FILE_ATTRIBUTE_DIRECTORY))) {
            if (error) *error = QStringLiteral("配置目录包含链接、重解析点或不可访问的位置，未开始导入。");
            return {};
        }
        const QString parent = nativePath(QFileInfo(current).absolutePath());
        if (parent == current || current.size() <= 3) break;
        current = parent;
    }
    const UINT drive = GetDriveTypeW(reinterpret_cast<LPCWSTR>(absolute.left(3).utf16()));
    if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE) {
        if (error) *error = QStringLiteral("暂不支持网络或特殊设备上的配置目录。");
        return {};
    }
    const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(absolute.utf16()), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        if (error) *error = QStringLiteral("无法核实配置目录的真实位置。");
        return {};
    }
    wchar_t buffer[32768] = {};
    const DWORD length = GetFinalPathNameByHandleW(handle, buffer, DWORD(sizeof(buffer) / sizeof(buffer[0])), FILE_NAME_NORMALIZED);
    CloseHandle(handle);
    if (!length || length >= DWORD(sizeof(buffer) / sizeof(buffer[0]))) {
        if (error) *error = QStringLiteral("无法核实配置目录的真实位置。");
        return {};
    }
    QString result = QString::fromWCharArray(buffer, int(length));
    if (result.startsWith(QStringLiteral("\\\\?\\UNC\\"), Qt::CaseInsensitive)) return {};
    if (result.startsWith(QStringLiteral("\\\\?\\"))) result.remove(0, 4);
    return nativePath(QDir::cleanPath(result));
}
bool samePath(const QString &a, const QString &b) { return a.compare(b, Qt::CaseInsensitive) == 0; }
bool within(const QString &child, const QString &parent) { return child.startsWith(parent + QLatin1Char('\\'), Qt::CaseInsensitive); }
QString plannedDirectory(const QString &path, QString *error) {
    if (path.trimmed().isEmpty()) return {};
    const QString absolute = nativePath(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(absolute.utf16()));
    if (attributes != INVALID_FILE_ATTRIBUTES) return finalDirectory(absolute, error);
    const DWORD missing = GetLastError();
    if (missing != ERROR_FILE_NOT_FOUND && missing != ERROR_PATH_NOT_FOUND) {
        if (error) *error = QStringLiteral("当前配置目录暂时不可访问，请检查路径后重试。");return {};
    }
    const QString name = QFileInfo(absolute).fileName();
    if (absolute.size() < 4 || absolute.size() > 220 || name.isEmpty()
        || name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) {
        if (error) *error = QStringLiteral("当前配置目标不是有效的本地专用目录。");return {};
    }
    for (QChar character : name) if (character.unicode() < 32 || QStringLiteral("<>:\"/\\|?*").contains(character)) {
        if (error) *error = QStringLiteral("当前配置目录名称包含无效字符。");return {};
    }
    const QString parent = finalDirectory(QFileInfo(absolute).absolutePath(), error);
    return parent.isEmpty() ? QString() : nativePath(QDir(parent).filePath(name));
}
bool safeProfile(const QString &path, QString *error) {
    QStringList protectedRoots;
    for (const char *name : {"USERPROFILE", "APPDATA", "LOCALAPPDATA", "WINDIR", "ProgramFiles", "ProgramFiles(x86)", "ProgramData"}) {
        const QString value = qEnvironmentVariable(name);
        QString ignored;
        if (!value.isEmpty()) {
            const QString root = finalDirectory(value, &ignored);
            if (!root.isEmpty()) protectedRoots.append(root);
        }
    }
    QString ignored;
    protectedRoots.append(finalDirectory(QCoreApplication::applicationDirPath(), &ignored));
    for (const QString &root : protectedRoots) if (!root.isEmpty() && (samePath(path, root) || within(root, path))) {
        if (error) *error = QStringLiteral("该目录是用户、系统或程序根目录，不能整体导入或替换。请选择专用的 TeamSpeak 配置子目录。");
        return false;
    }
    return true;
}
bool databaseMarker(const QString &directory, QString *error, bool currentOnly = false) {
    struct OpenFiles {
        HANDLE handles[4] = {INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE};
        ~OpenFiles() { for (HANDLE handle : handles) if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    } files;
    const QStringList suffixes = {QString(), QStringLiteral("-wal"), QStringLiteral("-shm"), QStringLiteral("-journal")};
    for (int index = 0; index < suffixes.size(); ++index) {
        const QString file = nativePath(QDir(directory).filePath(QStringLiteral("settings.db") + suffixes[index]));
        const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(file.utf16()));
        if (attributes == INVALID_FILE_ATTRIBUTES && index != 0 && GetLastError() == ERROR_FILE_NOT_FOUND) continue;
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
            if (error) *error = QStringLiteral("配置数据库或侧文件不存在、不是普通文件或包含链接。");return false;
        }
        files.handles[index] = CreateFileW(reinterpret_cast<LPCWSTR>(file.utf16()), GENERIC_READ | FILE_READ_ATTRIBUTES,
            currentOnly ? FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE : 0, nullptr,
            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        BY_HANDLE_FILE_INFORMATION information = {};
        if (files.handles[index] == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(files.handles[index], &information)) {
            if (error) *error = QStringLiteral("旧配置仍在使用或无法独占读取，请先退出使用它的客户端。");return false;
        }
        if (information.nNumberOfLinks != 1 || (information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
            if (error) *error = QStringLiteral("配置数据库或侧文件包含链接，未识别为可导入目录。");return false;
        }
    }
    char header[16] = {};DWORD count = 0;
    if (!ReadFile(files.handles[0], header, sizeof(header), &count, nullptr) || count != sizeof(header)
        || QByteArray(header, sizeof(header)) != QByteArray("SQLite format 3\0", 16)) {
        if (error) *error = QStringLiteral("settings.db 不是受支持的 SQLite 配置数据库。");return false;
    }
    return true;
}
bool mixedProgramDirectory(const QString &directory) {
    for (const QString &name : {QStringLiteral("ts3client_win64.exe"), QStringLiteral("ts3client_win32.exe"),
        QStringLiteral("QtWebEngineProcess.exe"), QStringLiteral("Qt5Core.dll"), QStringLiteral("Qt5Widgets.dll")}) {
        const QString file = nativePath(QDir(directory).filePath(name));
        if (GetFileAttributesW(reinterpret_cast<LPCWSTR>(file.utf16())) != INVALID_FILE_ATTRIBUTES) return true;
    }
    return false;
}
QString chooseDetectedSource(QWidget *parent, const ConfigImportSourceDetection &detected) {
    if (detected.candidateDirectories.size() == 1 && detected.rejectedCandidates.isEmpty()) return detected.candidateDirectories.first();
    QDialog dialog(parent);dialog.setWindowTitle(QStringLiteral("选择要导入的配置目录"));dialog.setMinimumWidth(620);
    dialog.setObjectName(QStringLiteral("MacLightImportSourceCandidates"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *intro = new QLabel(QStringLiteral("检测到多个可能位置，或有位置无法安全读取。请明确选择一份配置；工具不会自动任选。数据库完整结构仍会在正式导入前核验。"), &dialog);
    intro->setWordWrap(true);intro->setTextFormat(Qt::PlainText);layout->addWidget(intro);
    auto *list = new QListWidget(&dialog);list->setObjectName(QStringLiteral("MacLightImportCandidateList"));layout->addWidget(list);
    for (const QString &candidate : detected.candidateDirectories) list->addItem(candidate);
    if (!detected.rejectedCandidates.isEmpty()) {
        auto *rejected = new QLabel(QStringLiteral("以下位置未列为可选项：\n%1").arg(detected.rejectedCandidates.join(QStringLiteral("\n\n"))), &dialog);
        rejected->setWordWrap(true);rejected->setTextFormat(Qt::PlainText);layout->addWidget(rejected);
    }
    auto *buttons = new QDialogButtonBox(&dialog);auto *accept = buttons->addButton(QStringLiteral("使用所选配置"), QDialogButtonBox::AcceptRole);
    accept->setEnabled(false);accept->setAutoDefault(false);
    auto *cancel = buttons->addButton(QStringLiteral("取消"), QDialogButtonBox::RejectRole);cancel->setDefault(true);cancel->setFocus(Qt::OtherFocusReason);layout->addWidget(buttons);
    QObject::connect(list, &QListWidget::currentRowChanged, &dialog, [accept](int row) { accept->setEnabled(row >= 0); });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted || !list->currentItem()) return {};
    return list->currentItem()->text();
}
void warning(QWidget *parent, const QString &text) {
    QDialog box(parent);box.setWindowTitle(QStringLiteral("旧配置导入"));box.setMinimumWidth(460);
    auto *layout = new QVBoxLayout(&box);auto *label = new QLabel(text, &box);label->setWordWrap(true);label->setTextFormat(Qt::PlainText);layout->addWidget(label);
    auto *buttons = new QDialogButtonBox(&box);buttons->addButton(QStringLiteral("确定"), QDialogButtonBox::AcceptRole);layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &box, &QDialog::accept);box.exec();
}
bool saveFile(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return false;
    return file.write(bytes) == bytes.size() && file.flush();
}
bool privateJob(const QString &path) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    DWORD bytes = 0;GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
    QByteArray data(int(bytes), '\0');
    if (!GetTokenInformation(token, TokenUser, data.data(), bytes, &bytes)) { CloseHandle(token);return false; }
    CloseHandle(token);
    LPWSTR sid = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(data.data())->User.Sid, &sid)) return false;
    const QString descriptor = QStringLiteral("D:P(A;OICI;FA;;;%1)(A;OICI;FA;;;SY)").arg(QString::fromWCharArray(sid));
    LocalFree(sid);
    PSECURITY_DESCRIPTOR security = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(reinterpret_cast<LPCWSTR>(descriptor.utf16()), SDDL_REVISION_1, &security, nullptr)) return false;
    SECURITY_ATTRIBUTES attributes = {sizeof(SECURITY_ATTRIBUTES), security, FALSE};
    const BOOL result = CreateDirectoryW(reinterpret_cast<LPCWSTR>(path.utf16()), &attributes);
    LocalFree(security);return result != FALSE;
}
QString quoteArgument(const QString &value) {
    QString quoted = QStringLiteral("\"");int slashes = 0;
    for (QChar character : value) {
        if (character == QLatin1Char('\\')) { ++slashes;continue; }
        if (character == QLatin1Char('"')) quoted += QString(slashes * 2 + 1, QLatin1Char('\\'));
        else quoted += QString(slashes, QLatin1Char('\\'));
        quoted += character;slashes = 0;
    }
    quoted += QString(slashes * 2, QLatin1Char('\\'));return quoted + QLatin1Char('"');
}
bool launchWorker(const QString &worker, const QString &request, HANDLE *workerHandle) {
    wchar_t windows[MAX_PATH] = {};
    if (!GetWindowsDirectoryW(windows, MAX_PATH)) return false;
    const QString executable = QString::fromWCharArray(windows) + QStringLiteral("\\System32\\WindowsPowerShell\\v1.0\\powershell.exe");
    QString command = quoteArgument(executable) + QStringLiteral(" -NoProfile -NonInteractive -ExecutionPolicy Bypass -STA -File ")
        + quoteArgument(worker) + QStringLiteral(" -RequestPath ") + quoteArgument(request);
    // 子任务使用自己的规范长路径目录，避免继承客户端当前位置影响系统组件加载。
    QString directoryError;
    const QString workingDirectory = finalDirectory(QFileInfo(worker).absolutePath(), &directoryError);
    if (workingDirectory.isEmpty()) return false;
    std::wstring mutableCommand = command.toStdWString();
    struct StandardHandles {
        HANDLE values[3] = {INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE};
        ~StandardHandles() { for (HANDLE handle : values) if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    } standard;
    SECURITY_ATTRIBUTES inheritable = {sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    standard.values[0] = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    standard.values[1] = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    standard.values[2] = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    for (HANDLE handle : standard.values) if (handle == INVALID_HANDLE_VALUE) return false;
    SIZE_T attributeBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
    struct AttributeStorage {
        LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
        bool initialized = false;
        ~AttributeStorage() { if (initialized) DeleteProcThreadAttributeList(list);if (list) HeapFree(GetProcessHeap(), 0, list); }
    } attributes;
    attributes.list = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(HeapAlloc(GetProcessHeap(), 0, attributeBytes));
    if (!attributes.list || !InitializeProcThreadAttributeList(attributes.list, 1, 0, &attributeBytes)) return false;
    attributes.initialized = true;
    if (!UpdateProcThreadAttribute(attributes.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, standard.values, sizeof(standard.values), nullptr, nullptr)) return false;
    STARTUPINFOEXW startup = {};startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;startup.StartupInfo.wShowWindow = SW_HIDE;
    startup.StartupInfo.hStdInput = standard.values[0];startup.StartupInfo.hStdOutput = standard.values[1];startup.StartupInfo.hStdError = standard.values[2];
    startup.lpAttributeList = attributes.list;
    PROCESS_INFORMATION process = {};
    // 只继承上述三个专用标准句柄，不能把客户端数据库或其它业务句柄交给任务。
    const BOOL started = CreateProcessW(reinterpret_cast<LPCWSTR>(executable.utf16()), &mutableCommand[0], nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | EXTENDED_STARTUPINFO_PRESENT, nullptr, reinterpret_cast<LPCWSTR>(workingDirectory.utf16()), &startup.StartupInfo, &process);
    if (started) { CloseHandle(process.hThread);*workerHandle = process.hProcess; }
    return started != FALSE;
}

class ImportProgress final : public QDialog {
public:
    const QString job;
    QLabel *message;
    QPushButton *cancel;
    QTimer *timer;
    bool exitRequested = false;
    bool finished = false;
    HANDLE workerHandle = nullptr;
    QElapsedTimer started;
    QElapsedTimer exitWait;
    explicit ImportProgress(const QString &directory, HANDLE handle, QWidget *parent) : QDialog(parent), job(directory), workerHandle(handle) {
        setAttribute(Qt::WA_DeleteOnClose);setWindowTitle(QStringLiteral("安全导入旧配置"));setMinimumWidth(480);
        setObjectName(QStringLiteral("MacLightConfigImportProgress"));
        setProperty("maclightImportWorkerPid", qulonglong(GetProcessId(handle)));
        setProperty("maclightImportTaskDirectory", directory);
        auto *layout = new QVBoxLayout(this);message = new QLabel(QStringLiteral("正在核实旧配置，尚未退出客户端……"), this);
        message->setWordWrap(true);message->setTextFormat(Qt::PlainText);layout->addWidget(message);cancel = new QPushButton(QStringLiteral("取消导入"), this);layout->addWidget(cancel);
        timer = new QTimer(this);timer->setInterval(150);
        started.start();
        connect(cancel, &QPushButton::clicked, this, [this] { cancelImport(); });
    }
    ~ImportProgress() override { if (workerHandle) CloseHandle(workerHandle); }
    void cancelImport() {
        if (finished) { close();return; }
        QFile flag(QDir(job).filePath(QStringLiteral("cancel.flag")));
        if (flag.open(QIODevice::WriteOnly)) flag.close();
        message->setText(QStringLiteral("已请求取消；当前配置不会在客户端运行时被替换。"));cancel->setEnabled(false);
    }
    void reject() override { if (finished) QDialog::reject();else cancelImport(); }
    bool nativeEvent(const QByteArray &type, void *message, long *result) override {
        const MSG *native = static_cast<const MSG *>(message);
        if (!finished && native && ((native->message == WM_SYSCOMMAND && (native->wParam & 0xfff0) == SC_CLOSE) || native->message == WM_CLOSE
            || (native->message == WM_SYSKEYDOWN && native->wParam == VK_F4 && (native->lParam & (1L << 29))))) {
            cancelImport();if (result) *result = 0;return true;
        }
        return QDialog::nativeEvent(type, message, result);
    }
    void keyPressEvent(QKeyEvent *event) override {
        if (!finished && (event->key() == Qt::Key_Escape || (event->key() == Qt::Key_F4 && event->modifiers().testFlag(Qt::AltModifier)))) {
            cancelImport();event->accept();return;
        }
        QDialog::keyPressEvent(event);
    }
    void closeEvent(QCloseEvent *event) override {
        // 原生退出会关闭所有窗口；仅用户主动关闭才请求取消。
        if (!finished) {
            if (!exitRequested) { cancelImport();event->ignore();return; }
            // 原生关闭不进入 QDialog::reject，避免把正常退出当作用户取消。
            setAttribute(Qt::WA_DeleteOnClose, false);event->accept();return;
        }
        setAttribute(Qt::WA_DeleteOnClose, true);
        QDialog::closeEvent(event);
    }
};

void prepareImport(QWidget *parent, const QString &source, const QString &target, const std::function<void()> &nativeExit) {
    QString error;
    const QString temporary = finalDirectory(QDir::tempPath(), &error);
    if (temporary.isEmpty()) { warning(parent, error);return; }
    const QString identifier = QUuid::createUuid().toString(QUuid::Id128);
    const QString job = nativePath(QDir(temporary).filePath(QStringLiteral("MacLightConfigImport-") + identifier));
    const QString backup = target + QStringLiteral(".import-backup-") + identifier;
    QDialog confirm(parent);confirm.setWindowTitle(QStringLiteral("确认安全导入"));confirm.setObjectName(QStringLiteral("MacLightImportConfirmation"));confirm.setMinimumWidth(580);
    auto *confirmLayout = new QVBoxLayout(&confirm);
    auto *summary = new QLabel(QStringLiteral("旧配置：\n%1\n\n当前实际配置：\n%2\n\n确认后将先检查旧配置，再通过原生退出动作关闭客户端。退出完成后，外部任务会完整备份当前配置、导入旧资料并重启。若退出被取消，资料不会替换。\n\n当前配置的备份位置：\n%3\n\n导入会替换当前配置中的身份、书签及历史资料；不会合并正在运行的数据库。请选择您有权使用的配置。").arg(source, target, backup), &confirm);
    summary->setObjectName(QStringLiteral("MacLightImportConfirmationSummary"));
    summary->setWordWrap(true);summary->setTextFormat(Qt::PlainText);confirmLayout->addWidget(summary);
    auto *confirmButtons = new QDialogButtonBox(&confirm);
    confirmButtons->addButton(QStringLiteral("备份并退出导入"), QDialogButtonBox::AcceptRole);
    auto *no = confirmButtons->addButton(QStringLiteral("取消"), QDialogButtonBox::RejectRole);no->setDefault(true);confirmLayout->addWidget(confirmButtons);
    QObject::connect(confirmButtons, &QDialogButtonBox::accepted, &confirm, &QDialog::accept);
    QObject::connect(confirmButtons, &QDialogButtonBox::rejected, &confirm, &QDialog::reject);
    if (confirm.exec() != QDialog::Accepted) return;
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) { warning(parent, QStringLiteral("无法核实客户端启动时间，未开始导入。"));return; }
    const quint64 fileTicks = (quint64(created.dwHighDateTime) << 32) | created.dwLowDateTime;
    const QString startTicks = QString::number(fileTicks + Q_UINT64_C(504911232000000000));
    const QString programDirectory = finalDirectory(QCoreApplication::applicationDirPath(), &error);
    if (programDirectory.isEmpty()) { warning(parent, error);return; }
    const QString executable = nativePath(QDir(programDirectory).filePath(QFileInfo(QCoreApplication::applicationFilePath()).fileName()));
    QFile application(executable);
    if (!application.open(QIODevice::ReadOnly)) { warning(parent, QStringLiteral("无法核实原客户端程序，未开始导入。"));return; }
    QCryptographicHash digest(QCryptographicHash::Sha256);
    if (!digest.addData(&application)) { warning(parent, QStringLiteral("无法核实原客户端程序，未开始导入。"));return; }
    QJsonArray arguments;
    // 不重放包含服务器地址或密码的连接参数；仅保留原配置选择参数。
    for (const QString &arg : QCoreApplication::arguments().mid(1)) {
        if (arg.compare(QStringLiteral("-localconfig"), Qt::CaseInsensitive) == 0 || arg.compare(QStringLiteral("-homeconfig"), Qt::CaseInsensitive) == 0
            || arg.startsWith(QStringLiteral("-configname="), Qt::CaseInsensitive)) arguments.append(arg);
    }
    const QJsonObject request{{QStringLiteral("kind"), QStringLiteral("maclight-config-import-v1")},
        {QStringLiteral("jobId"), identifier}, {QStringLiteral("source"), source}, {QStringLiteral("target"), target},
        {QStringLiteral("backup"), backup}, {QStringLiteral("parentPid"), int(GetCurrentProcessId())},
        {QStringLiteral("parentStartTicks"), startTicks}, {QStringLiteral("executable"), executable},
        {QStringLiteral("executableSha256"), QString::fromLatin1(digest.result().toHex())}, {QStringLiteral("arguments"), arguments}};
    QFile resource(QStringLiteral(":/maclight/controls/config-import-worker.txt"));
    if (!resource.open(QIODevice::ReadOnly)) { warning(parent, QStringLiteral("缺少配置导入资源，未开始导入。请使用完整构建的皮肤。"));return; }
    const QString worker = QDir(job).filePath(QStringLiteral("Worker.ps1"));
    const QString requestPath = QDir(job).filePath(QStringLiteral("request.json"));
    HANDLE workerHandle = nullptr;
    if (!privateJob(job) || !saveFile(worker, resource.readAll()) || !saveFile(requestPath, QJsonDocument(request).toJson(QJsonDocument::Compact)) || !launchWorker(worker, requestPath, &workerHandle)) {
        warning(parent, QStringLiteral("无法在私有临时目录启动导入任务，当前配置未改。请检查权限或系统 PowerShell 是否可用。"));return;
    }
    auto *progress = new ImportProgress(job, workerHandle, nullptr);importProgress = progress;
    QObject::connect(progress->timer, &QTimer::timeout, progress, [progress, nativeExit] {
        QFile status(QDir(progress->job).filePath(QStringLiteral("status.json")));
        DWORD exitCode = STILL_ACTIVE;
        const bool exited = WaitForSingleObject(progress->workerHandle, 0) == WAIT_OBJECT_0;
        if (exited) GetExitCodeProcess(progress->workerHandle, &exitCode);
        if (!status.open(QIODevice::ReadOnly)) {
            if (exited || progress->started.elapsed() > 45000) {
                progress->cancelImport();progress->finished = true;progress->cancel->setEnabled(true);
                progress->cancel->setText(QStringLiteral("关闭"));progress->message->setText(exited
                    ? QStringLiteral("导入任务提前退出（代码 %1），客户端和当前配置未改。请检查系统 PowerShell 是否被策略阻止。").arg(exitCode)
                    : QStringLiteral("导入任务未能完成启动，已请求取消。客户端和当前配置保持不变，请检查系统 PowerShell。"));progress->timer->stop();
            }
            return;
        }
        const QJsonDocument document = QJsonDocument::fromJson(status.readAll());
        if (!document.isObject()) {
            if (exited || progress->started.elapsed() > 45000) {
                progress->cancelImport();progress->finished = true;progress->cancel->setEnabled(true);progress->cancel->setText(QStringLiteral("关闭"));
                progress->message->setText(QStringLiteral("导入任务状态无法核实，已请求取消；客户端和当前配置未改。"));progress->timer->stop();
            }
            return;
        }
        const QJsonObject value = document.object();const QString state = value.value(QStringLiteral("state")).toString();
        progress->message->setText(value.value(QStringLiteral("message")).toString());
        if (exited && !progress->exitRequested && state != QStringLiteral("failed") && state != QStringLiteral("cancelled") && state != QStringLiteral("completed")) {
            progress->cancelImport();progress->finished = true;progress->cancel->setEnabled(true);progress->cancel->setText(QStringLiteral("关闭"));
            progress->message->setText(QStringLiteral("导入任务已提前退出（代码 %1），未请求客户端退出，当前配置未改。").arg(exitCode));progress->timer->stop();return;
        }
        if (state == QStringLiteral("preparing") && (exited || progress->started.elapsed() > 45000)) {
            progress->cancelImport();progress->finished = true;progress->cancel->setEnabled(true);progress->cancel->setText(QStringLiteral("关闭"));
            progress->message->setText(QStringLiteral("导入任务初始化未完成（退出代码 %1），当前配置未改。请检查系统 PowerShell。 ").arg(exitCode));progress->timer->stop();return;
        }
        if (state == QStringLiteral("ready") && !progress->exitRequested && progress->cancel->isEnabled()) {
            progress->exitRequested = true;progress->exitWait.start();nativeExit();
        }
        if (state == QStringLiteral("ready") && progress->exitRequested && progress->exitWait.elapsed() > 30000 && progress->cancel->isEnabled()) {
            progress->cancelImport();progress->show();
        }
        if (state == QStringLiteral("failed") || state == QStringLiteral("cancelled") || state == QStringLiteral("completed")) {
            progress->finished = true;progress->cancel->setEnabled(true);progress->cancel->setText(QStringLiteral("关闭"));progress->timer->stop();
        }
    });
    progress->timer->start();progress->show();
}
}

ConfigImportSourceDetection detectConfigImportSources(const QString &directory, ConfigImportSourceKind kind, const QString &targetDirectory) {
    ConfigImportSourceDetection result;
    const QString selected = finalDirectory(directory, &result.error);
    if (selected.isEmpty() || !safeProfile(selected, &result.error)) return result;
    // 来源识别与当前目标是否已初始化相互独立；真正导入前再重新核实目标。
    QString targetError;
    QString target = plannedDirectory(targetDirectory, &targetError);
    if (!target.isEmpty() && !safeProfile(target, &targetError)) target.clear();
    result.selectedDirectory = selected;
    QStringList locations;
    if (kind == ConfigImportSourceKind::ClientDirectory) locations.append(nativePath(QDir(selected).filePath(QStringLiteral("config"))));
    locations.append(selected);
    for (const QString &location : locations) {
        const QString ordinary = nativePath(location);
        const DWORD directoryAttributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(ordinary.utf16()));
        if (directoryAttributes == INVALID_FILE_ATTRIBUTES && (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND)) continue;
        if (directoryAttributes != INVALID_FILE_ATTRIBUTES && (directoryAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            result.rejectedCandidates.append(QStringLiteral("%1\n此位置是链接，不会读取其目标。").arg(location));
            continue;
        }
        QString error;
        const QString candidate = finalDirectory(location, &error);
        if (candidate.isEmpty() || !safeProfile(candidate, &error)) {
            result.rejectedCandidates.append(QStringLiteral("%1\n%2").arg(location, error));continue;
        }
        const QString marker = nativePath(QDir(candidate).filePath(QStringLiteral("settings.db")));
        const DWORD markerAttributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(marker.utf16()));
        if (markerAttributes == INVALID_FILE_ATTRIBUTES && (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND)) continue;
        if (!target.isEmpty() && samePath(candidate, target)) {
            // 当前正在使用的数据库只作共享只读识别，绝不作为待复制的旧配置。
            if (!mixedProgramDirectory(candidate) && databaseMarker(candidate, &error, true)) result.currentDirectory = candidate;
            else result.rejectedCandidates.append(QStringLiteral("%1\n%2").arg(candidate, error));
            continue;
        }
        if (!target.isEmpty() && (samePath(candidate, target) || within(candidate, target) || within(target, candidate))) {
            result.rejectedCandidates.append(QStringLiteral("%1\n旧目录和当前目录不能相同，也不能互为子目录。").arg(candidate));continue;
        }
        if (mixedProgramDirectory(candidate)) {
            result.rejectedCandidates.append(QStringLiteral("%1\n该目录混放了客户端程序和数据库，不能整根导入。请另选专用配置目录，避免将旧 EXE 或 DLL 复制到个人配置。").arg(candidate));continue;
        }
        if (!databaseMarker(candidate, &error)) {
            result.rejectedCandidates.append(QStringLiteral("%1\n%2").arg(candidate, error));continue;
        }
        bool duplicate = false;for (const QString &existing : result.candidateDirectories) if (samePath(candidate, existing)) { duplicate = true;break; }
        if (!duplicate) result.candidateDirectories.append(candidate);
    }
    if (result.candidateDirectories.isEmpty() && !result.currentDirectory.isEmpty()) {
        result.error = QStringLiteral("已识别当前正在使用的配置，无需重复导入。请选择另一份旧配置。");
    } else if (result.candidateDirectories.isEmpty()) {
        result.error = result.rejectedCandidates.isEmpty()
            ? QStringLiteral("没有找到有效的 settings.db。请选择直接包含此文件的配置目录，或包含 config 子目录的旧客户端目录；自定义位置请直接选择实际配置目录。")
            : QStringLiteral("没有可安全导入的配置目录：\n%1").arg(result.rejectedCandidates.join(QStringLiteral("\n\n")));
    } else result.error.clear();
    return result;
}

ConfigImportSourceDetection detectStandardConfigImportSources() {
    ConfigImportSourceDetection result;
    QStringList locations;
    const QString roaming = qEnvironmentVariable("APPDATA");
    if (!roaming.isEmpty()) locations.append(QDir(roaming).filePath(QStringLiteral("TS3Client")));
    locations.append(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("config")));
    const QString target = activeConfigDirectory();
    for (const QString &location : locations) {
        const ConfigImportSourceDetection detected = detectConfigImportSources(location, ConfigImportSourceKind::ConfigurationDirectory, target);
        QStringList found = detected.candidateDirectories;
        if (!detected.currentDirectory.isEmpty()) found.append(detected.currentDirectory);
        for (const QString &candidate : found) {
            bool duplicate = false;
            for (const QString &existing : result.candidateDirectories) if (samePath(existing, candidate)) { duplicate = true;break; }
            if (!duplicate) result.candidateDirectories.append(candidate);
        }
        result.rejectedCandidates.append(detected.rejectedCandidates);
    }
    if (result.candidateDirectories.isEmpty()) result.error = QStringLiteral("暂未发现可读取的标准配置。仍可使用“选择配置目录”或“选择旧客户端目录”，识别过程不会修改文件。");
    return result;
}

QString activeConfigDirectory(QString *error) {
    if (error) error->clear();
    if (!qApp || QThread::currentThread() != qApp->thread()) {
        if (error) *error = QStringLiteral("请在客户端界面中读取当前配置目录。");return {};
    }
    const QString cache = nativeAvatarCacheRoot();
    QString root;
    if (!cache.isEmpty()) root = plannedDirectory(QFileInfo(cache).absolutePath(), error);
    else {
        // 无确切原生根时不推测自定义名称、注册表或启动器选择，避免覆盖另一份资料。
        bool custom = !qEnvironmentVariable("TS3_CONFIG_DIR").isEmpty();
        for (const QString &argument : QCoreApplication::arguments().mid(1)) {
            if (argument.compare(QStringLiteral("-homeconfig"), Qt::CaseInsensitive) == 0
                || argument.compare(QStringLiteral("-localconfig"), Qt::CaseInsensitive) == 0
                || argument.startsWith(QStringLiteral("-configname="), Qt::CaseInsensitive)) custom = true;
        }
        if (custom) {
            if (error) *error = QStringLiteral("检测到自定义配置选择，当前实际目录尚待客户端确认。仍可选择并识别旧配置；确认目标前不会导入。");return {};
        }
        const QString roaming = qEnvironmentVariable("APPDATA");
        if (!roaming.isEmpty()) root = plannedDirectory(QDir(roaming).filePath(QStringLiteral("TS3Client")), error);
        if (root.isEmpty() && error && error->isEmpty()) *error = QStringLiteral("暂时无法确认当前配置目录。仍可选择并识别旧配置，目标确认前不会导入。");
    }
    if (!root.isEmpty() && !safeProfile(root, error)) return {};
    return root;
}

namespace {
class ImportDialog final : public QDialog {
public:
    explicit ImportDialog(QWidget *parent) : QDialog(parent) {}
    void fitAvailableSize() {
        QScreen *screen = windowHandle() ? windowHandle()->screen() : nullptr;
        if (!screen && parentWidget() && parentWidget()->windowHandle()) screen = parentWidget()->windowHandle()->screen();
        if (!screen) screen = QApplication::primaryScreen();
        if (!screen) return;
        const QSize available = screen->availableGeometry().size();
        // 使用逻辑尺寸给原 42px 标题和屏幕边缘留白；只约束窗口，不压缩文字或原控件。
        const int maximumWidth = qMax(280, available.width() - 24);
        const int maximumHeight = qMax(240, available.height() - 42 - 16);
        setMinimumWidth(qMin(630, maximumWidth));
        const QSize maximum(maximumWidth, maximumHeight);
        if (maximumSize() != maximum) setMaximumSize(maximum);
    }
protected:
    bool event(QEvent *event) override {
        const bool handled = QDialog::event(event);
        if (event->type() == QEvent::Show || event->type() == QEvent::ScreenChangeInternal) fitAvailableSize();
        return handled;
    }
};
QLabel *importLabel(const QString &text, QWidget *parent, const char *role = nullptr) {
    auto *label = new QLabel(text, parent);label->setTextFormat(Qt::PlainText);label->setWordWrap(true);
    QSizePolicy policy = label->sizePolicy();policy.setHorizontalPolicy(QSizePolicy::Ignored);policy.setHeightForWidth(true);
    label->setMinimumWidth(0);label->setSizePolicy(policy);
    if (role) label->setProperty("importRole", role);
    return label;
}
QFrame *importCard(QWidget *parent, QVBoxLayout **layout) {
    auto *card = new QFrame(parent);card->setProperty("maclightImportCard", true);
    *layout = new QVBoxLayout(card);(*layout)->setContentsMargins(16, 13, 16, 14);(*layout)->setSpacing(8);
    return card;
}
void importStatus(QLabel *label, const QString &text, bool failed = false) {
    const bool changed = label->property("maclightImportError").toBool() != failed;
    label->setText(text);label->setProperty("maclightImportError", failed);
    if (changed) { label->style()->unpolish(label);label->style()->polish(label); }
    label->update();
}
}

void showConfigImportDialog(QWidget *parent, const std::function<void()> &requestNativeExit, bool firstRun) {
    if (importProgress) { importProgress->show();importProgress->raise();importProgress->activateWindow();return; }
    if (importDialog) { importDialog->show();importDialog->raise();importDialog->activateWindow();return; }
    auto *dialog = new ImportDialog(parent);importDialog = dialog;dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("导入旧配置"));dialog->setMinimumWidth(630);dialog->setObjectName(QStringLiteral("MacLightConfigImportDialog"));
    // B 方案：颜色全部取自主题引擎，深色/浅色主题下文字与按钮均清晰可读
    dialog->setStyleSheet(renderThemeTemplate(QStringLiteral(
        "QDialog#MacLightConfigImportDialog{font-family:'Microsoft YaHei UI';font-size:13px;color:${text};background:${side};}"
        "QDialog#MacLightConfigImportDialog QLabel{background:transparent;border:0;padding:0;color:${text2};}"
        "QDialog#MacLightConfigImportDialog QLabel[importRole=title]{font-size:20px;font-weight:600;color:${text};}"
        "QDialog#MacLightConfigImportDialog QLabel[importRole=heading]{font-size:14px;font-weight:600;color:${text};}"
        "QDialog#MacLightConfigImportDialog QLabel[importRole=muted]{color:${muted};}"
        "QDialog#MacLightConfigImportDialog QScrollArea#MacLightImportScrollArea,QWidget#MacLightImportScrollBody,QWidget#MacLightImportScrollViewport{background:transparent;border:0;}"
        "QDialog#MacLightConfigImportDialog QFrame[maclightImportCard=true]{background:${surface};border:1px solid ${border};border-radius:10px;}"
        "QDialog#MacLightConfigImportDialog QPushButton{min-height:30px;padding:3px 12px;border:1px solid ${border};border-radius:7px;background:${surface2};color:${text};}"
        "QDialog#MacLightConfigImportDialog QPushButton:hover{background:${hover};}"
        "QDialog#MacLightConfigImportDialog QPushButton:pressed{background:${selection};}"
        "QDialog#MacLightConfigImportDialog QPushButton:disabled{color:${disabled};background:${surface2};}"
        "QDialog#MacLightConfigImportDialog QPushButton#importPrimary{background:${accent};border-color:${accent};color:${accentText};}"
        "QDialog#MacLightConfigImportDialog QPushButton#importPrimary:hover{background:${accentHover};}"
        "QDialog#MacLightConfigImportDialog QPushButton#importPrimary:disabled{background:${surface2};border-color:${border};color:${disabled};}"
        "QDialog#MacLightConfigImportDialog QLineEdit,QDialog#MacLightConfigImportDialog QComboBox{min-height:29px;padding:3px 9px;border:1px solid ${border};border-radius:7px;background:${surface2};color:${text};}"
        "QDialog#MacLightConfigImportDialog QLineEdit:disabled,QDialog#MacLightConfigImportDialog QComboBox:disabled{color:${muted};}"
        "QDialog#MacLightConfigImportDialog QLabel[importRole=hint]{color:${accent};font-size:12px;}"
        "QDialog#MacLightConfigImportDialog QLabel[importRole=placeholder]{padding:10px 12px;border:1px dashed ${border};border-radius:8px;color:${muted};}"
        "QDialog#MacLightConfigImportDialog QLabel[importRole=cardTitle]{font-size:13px;font-weight:600;color:${text};}"
        "QDialog#MacLightConfigImportDialog QLabel[importRole=tag]{font-size:11px;padding:0px 6px;border-radius:4px;color:${talk};background:${talk/40};}"
        "QDialog#MacLightConfigImportDialog QLabel[importRole=radio]{border:2px solid ${faint};border-radius:9px;background:transparent;}"
        "QDialog#MacLightConfigImportDialog QLabel[importRole=radio][importOn=true]{border:2px solid ${accent};background:qradialgradient(cx:0.5,cy:0.5,radius:0.5,fx:0.5,fy:0.5,stop:0 ${accent},stop:0.42 ${accent},stop:0.5 transparent);}"
        "QDialog#MacLightConfigImportDialog QPushButton[importCard=true]{text-align:left;padding:0px;min-height:64px;background:${surface};border:1px solid ${border};border-radius:10px;}"
        "QDialog#MacLightConfigImportDialog QPushButton[importCard=true]:hover{border-color:${faint};background:${surface};}"
        "QDialog#MacLightConfigImportDialog QPushButton[importCard=true]:checked{border:2px solid ${accent};background:${accent/36};}"
        "QDialog#MacLightConfigImportDialog QPushButton#importPrimary[importReady=true]{border:3px solid ${accent/110};font-weight:600;}"
        "QDialog#MacLightConfigImportDialog QLabel#importStatus{padding:10px 12px;border:1px dashed ${border};border-radius:8px;background:transparent;color:${muted};}"
        "QDialog#MacLightConfigImportDialog QLabel#importStatus[importState=ok]{border:1px solid ${talk/150};background:${talk/30};color:${talk};}"
        "QDialog#MacLightConfigImportDialog QLabel#importStatus[importState=pending]{border:1px solid ${border};background:${surface};color:${text2};}"
        "QDialog#MacLightConfigImportDialog QLabel#importStatus[importState=error]{border:1px solid ${warn};background:${warnBg};color:${warn};}"
    )));
    auto *layout = new QVBoxLayout(dialog);layout->setContentsMargins(22, 20, 22, 18);layout->setSpacing(10);
    layout->addWidget(importLabel(QStringLiteral("导入旧配置"), dialog, "title"));
    layout->addWidget(importLabel(firstRun ? QStringLiteral("欢迎使用。可以先从旧客户端找回身份、书签和个人设置；没有旧配置可直接跳过。识别过程不会修改任何文件。")
                                           : QStringLiteral("找回身份、书签和个人设置。识别过程不会修改任何文件。"), dialog, "muted"));
    auto *scroll = new QScrollArea(dialog);scroll->setObjectName(QStringLiteral("MacLightImportScrollArea"));scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);scroll->setMinimumHeight(80);scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *body = new QWidget;body->setObjectName(QStringLiteral("MacLightImportScrollBody"));
    QSizePolicy bodyPolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);bodyPolicy.setHeightForWidth(true);
    body->setMinimumWidth(0);body->setSizePolicy(bodyPolicy);
    auto *bodyLayout = new QVBoxLayout(body);bodyLayout->setContentsMargins(0, 4, 0, 0);bodyLayout->setSpacing(10);
    scroll->setWidget(body);body->setAutoFillBackground(false);scroll->setAutoFillBackground(false);scroll->viewport()->setAutoFillBackground(false);
    scroll->viewport()->setObjectName(QStringLiteral("MacLightImportScrollViewport"));layout->addWidget(scroll, 1);

    // 3.7.4 方案 B：已找到的配置放在最上面，做成可点击的卡片；手动选择目录放在下方作为备选
    auto *foundHeader = new QHBoxLayout;foundHeader->setSpacing(8);
    foundHeader->addWidget(importLabel(QStringLiteral("已找到的配置"), body, "heading"), 1);
    auto *clickHint = importLabel(QStringLiteral("点击下方卡片即可选中"), body, "hint");clickHint->setAlignment(Qt::AlignRight | Qt::AlignVCenter);foundHeader->addWidget(clickHint, 1);
    bodyLayout->addLayout(foundHeader);
    auto *cardHost = new QWidget(body);auto *cardColumn = new QVBoxLayout(cardHost);cardColumn->setContentsMargins(0, 0, 0, 0);cardColumn->setSpacing(8);
    bodyLayout->addWidget(cardHost);
    auto *cards = new QButtonGroup(dialog);cards->setExclusive(true);
    auto *noneFound = importLabel(QStringLiteral("暂未在标准位置找到旧配置，请在下方手动选择目录。"), body, "placeholder");bodyLayout->addWidget(noneFound);noneFound->hide();

    bodyLayout->addWidget(importLabel(QStringLiteral("没找到？手动选择"), body, "muted"));
    auto *folders = new QHBoxLayout;folders->setSpacing(10);
    auto *chooseConfig = new QPushButton(QStringLiteral("选择配置目录"), body);chooseConfig->setObjectName(QStringLiteral("MacLightChooseConfigDirectoryButton"));
    auto *chooseClient = new QPushButton(QStringLiteral("选择旧客户端目录"), body);chooseClient->setObjectName(QStringLiteral("MacLightChooseClientDirectoryButton"));
    chooseConfig->setToolTip(QStringLiteral("选择直接包含 settings.db 的配置目录"));chooseClient->setToolTip(QStringLiteral("选择旧客户端的安装目录，会检查其中的 config 子目录"));
    folders->addWidget(chooseConfig, 1);folders->addWidget(chooseClient, 1);bodyLayout->addLayout(folders);

    // 识别结果：未选择时为虚线占位；识别成功为绿色并提示下一步；出错为橙色
    auto *status = importLabel(QStringLiteral("选择一个配置后，这里会显示识别结果。"), body);status->setObjectName(QStringLiteral("importStatus"));bodyLayout->addWidget(status);
    auto *candidates = new QComboBox(body);candidates->setObjectName(QStringLiteral("MacLightImportCandidateList"));candidates->hide();bodyLayout->addWidget(candidates);
    candidates->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);candidates->setMinimumContentsLength(8);
    candidates->setMinimumWidth(0);candidates->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    // 实际来源目录只作为内部状态保存（结果框中已显示），导入时仍以它为准
    auto *source = new QLineEdit(body);source->setReadOnly(true);source->setObjectName(QStringLiteral("MacLightImportResolvedDirectory"));source->hide();
    auto *selectedInput = importLabel(QString(), body, "muted");selectedInput->setObjectName(QStringLiteral("MacLightImportSelectedDirectory"));selectedInput->hide();bodyLayout->addWidget(selectedInput);
    auto *actual = importLabel(QString(), body, "muted");actual->setObjectName(QStringLiteral("MacLightImportTargetDirectory"));actual->setTextInteractionFlags(Qt::TextSelectableByMouse);bodyLayout->addWidget(actual);
    const auto refreshTarget = [actual] {
        QString error;const QString target = activeConfigDirectory(&error);
        actual->setText(target.isEmpty() ? error : QStringLiteral("导入到当前客户端：") + nativePath(target));
        return target;
    };
    refreshTarget();
    bodyLayout->addStretch(1);

    auto *footerRow = new QHBoxLayout;footerRow->setSpacing(10);
    auto *footerHint = importLabel(QStringLiteral("请先在上方选择一个配置"), dialog, "muted");footerHint->setObjectName(QStringLiteral("MacLightImportFooterHint"));
    footerRow->addWidget(footerHint, 1);
    auto *footer = new QDialogButtonBox(dialog);
    auto *close = footer->addButton(firstRun ? QStringLiteral("跳过") : QStringLiteral("关闭"), QDialogButtonBox::RejectRole);
    auto *start = footer->addButton(QStringLiteral("检查并准备导入"), QDialogButtonBox::AcceptRole);start->setObjectName(QStringLiteral("importPrimary"));start->setEnabled(false);
    footerRow->addWidget(footer);layout->addLayout(footerRow);
    for (QPushButton *button : {chooseConfig, chooseClient, close, start}) button->setAutoDefault(false);
    QObject::connect(footer, &QDialogButtonBox::rejected, dialog, &QDialog::close);

    // 结果框三种状态与底部按钮联动：成功时主按钮变亮并在底部写明下一步
    const auto setResult = [status, start, footerHint](const QString &state, const QString &text) {
        status->setText(text);
        if (status->property("importState").toString() != state) { status->setProperty("importState", state);status->style()->unpolish(status);status->style()->polish(status); }
        const bool ready = state == QLatin1String("ok");
        start->setEnabled(ready);
        start->setProperty("importReady", ready);start->style()->unpolish(start);start->style()->polish(start);
        footerHint->setText(ready ? QStringLiteral("导入前会自动完整备份当前配置，完成后自动重启")
            : state == QLatin1String("error") ? QStringLiteral("请换一个目录或配置再试") : QStringLiteral("请先在上方选择一个配置"));
    };
    const auto okText = [](const QString &directory) {
        return QStringLiteral("✓ 已识别有效配置\n%1\n下一步：点击右下角「检查并准备导入」").arg(nativePath(directory).replace(QLatin1Char('\\'), QStringLiteral("\\\u200B")));
    };
    QObject::connect(candidates, QOverload<int>::of(&QComboBox::currentIndexChanged), dialog, [source, candidates, setResult, okText](int row) {
        const QString selected = row < 0 ? QString() : candidates->itemData(row).toString();source->setText(selected);
        if (!selected.isEmpty()) setResult(QStringLiteral("ok"), okText(selected));
        else setResult(QStringLiteral("pending"), QStringLiteral("此位置有多份可读取配置，请在下拉列表中明确选择一份。"));
    });
    const auto acceptSelection = [source, candidates, selectedInput, setResult, okText, refreshTarget](const QString &directory, ConfigImportSourceKind kind, bool manual) {
        source->clear();candidates->clear();candidates->hide();
        selectedInput->setText(QStringLiteral("所选%1：%2").arg(kind == ConfigImportSourceKind::ClientDirectory ? QStringLiteral("旧客户端目录") : QStringLiteral("配置目录"), nativePath(directory)));
        selectedInput->setVisible(manual);
        const ConfigImportSourceDetection detected = detectConfigImportSources(directory, kind, refreshTarget());
        if (detected.candidateDirectories.isEmpty() && !detected.currentDirectory.isEmpty()) {
            setResult(QStringLiteral("error"), detected.error);return;
        }
        if (detected.candidateDirectories.isEmpty()) { setResult(QStringLiteral("error"), detected.error);return; }
        if (detected.candidateDirectories.size() == 1) {
            source->setText(detected.candidateDirectories.first());
            setResult(QStringLiteral("ok"), okText(detected.candidateDirectories.first()));
        } else {
            candidates->addItem(QStringLiteral("发现多份配置，请明确选择其中一份"), QString());
            for (const QString &candidate : detected.candidateDirectories) candidates->addItem(candidate, candidate);
            candidates->show();setResult(QStringLiteral("pending"), QStringLiteral("此位置有多份可读取配置，请在下拉列表中明确选择一份；不会自动任选。"));
        }
    };
    // 已找到的配置卡片：标题、路径与最近修改时间；当前用户的标准配置标“推荐”
    const ConfigImportSourceDetection standard = detectStandardConfigImportSources();
    const QString roaming = qEnvironmentVariable("APPDATA");
    for (const QString &candidate : standard.candidateDirectories) {
        auto *card = new QPushButton(cardHost);card->setObjectName(QStringLiteral("MacLightImportFoundCard"));card->setCheckable(true);card->setProperty("importCard", true);card->setAutoDefault(false);
        card->setCursor(Qt::PointingHandCursor);card->setMinimumHeight(64);
        auto *row = new QHBoxLayout(card);row->setContentsMargins(14, 10, 14, 10);row->setSpacing(12);
        auto *texts = new QVBoxLayout;texts->setSpacing(2);
        const bool recommended = !roaming.isEmpty() && samePath(QDir(roaming).filePath(QStringLiteral("TS3Client")), candidate);
        auto *titleRow = new QHBoxLayout;titleRow->setSpacing(6);
        auto *title = new QLabel(recommended ? QStringLiteral("TeamSpeak 3（当前用户）") : QStringLiteral("客户端目录中的配置"), card);title->setProperty("importRole", "cardTitle");
        titleRow->addWidget(title);
        if (recommended) { auto *tag = new QLabel(QStringLiteral("推荐"), card);tag->setProperty("importRole", "tag");titleRow->addWidget(tag); }
        titleRow->addStretch(1);texts->addLayout(titleRow);
        // 长路径从中间省略（保留盘符与末级目录），悬停显示完整路径
        auto *path = importLabel(QString(), card, "muted");path->setWordWrap(false);
        path->setText(path->fontMetrics().elidedText(nativePath(candidate), Qt::ElideMiddle, 420));card->setToolTip(nativePath(candidate));texts->addWidget(path);
        const QFileInfo database(QDir(candidate).filePath(QStringLiteral("settings.db")));
        if (database.exists()) texts->addWidget(importLabel(QStringLiteral("最近修改：") + database.lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm")), card, "muted"));
        row->addLayout(texts, 1);
        auto *radio = new QLabel(card);radio->setProperty("importRole", "radio");radio->setFixedSize(18, 18);row->addWidget(radio);
        for (QLabel *label : card->findChildren<QLabel *>()) label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        cards->addButton(card);cardColumn->addWidget(card);
        QObject::connect(card, &QPushButton::toggled, card, [radio](bool on) { radio->setProperty("importOn", on);radio->style()->unpolish(radio);radio->style()->polish(radio); });
        QObject::connect(card, &QPushButton::clicked, dialog, [acceptSelection, candidate] { acceptSelection(candidate, ConfigImportSourceKind::ConfigurationDirectory, false); });
    }
    if (standard.candidateDirectories.isEmpty()) { noneFound->show();clickHint->hide();cardHost->hide(); }
    const auto clearCards = [cards] {
        cards->setExclusive(false);
        for (QAbstractButton *button : cards->buttons()) button->setChecked(false);
        cards->setExclusive(true);
    };
    const auto selectFolder = [dialog, source, acceptSelection, clearCards](ConfigImportSourceKind kind) {
        const bool client = kind == ConfigImportSourceKind::ClientDirectory;
        QFileDialog picker(dialog, client ? QStringLiteral("选取旧客户端目录") : QStringLiteral("选取旧配置目录"));picker.setOption(QFileDialog::DontUseNativeDialog);
        picker.setOption(QFileDialog::ReadOnly);picker.setOption(QFileDialog::DontResolveSymlinks);picker.setFileMode(QFileDialog::Directory);
        picker.setOption(QFileDialog::ShowDirsOnly);picker.setAcceptMode(QFileDialog::AcceptOpen);
        QString initial = source->text();if (initial.isEmpty()) initial = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
        if (!initial.isEmpty()) picker.setDirectory(initial);
        picker.setLabelText(QFileDialog::LookIn, QStringLiteral("查找范围"));picker.setLabelText(QFileDialog::FileName, client ? QStringLiteral("旧客户端目录") : QStringLiteral("旧配置目录"));
        picker.setLabelText(QFileDialog::FileType, QStringLiteral("目录"));picker.setLabelText(QFileDialog::Accept, QStringLiteral("选择"));picker.setLabelText(QFileDialog::Reject, QStringLiteral("取消"));
        if (picker.exec() == QDialog::Accepted && !picker.selectedFiles().isEmpty()) { clearCards();acceptSelection(picker.selectedFiles().first(), kind, true); }
    };
    QObject::connect(chooseConfig, &QPushButton::clicked, dialog, [selectFolder] { selectFolder(ConfigImportSourceKind::ConfigurationDirectory); });
    QObject::connect(chooseClient, &QPushButton::clicked, dialog, [selectFolder] { selectFolder(ConfigImportSourceKind::ClientDirectory); });
    QObject::connect(start, &QPushButton::clicked, dialog, [dialog, source, setResult, refreshTarget, requestNativeExit] {
        if (importProgress) { importProgress->show();importProgress->raise();return; }
        if (source->text().isEmpty()) { setResult(QStringLiteral("error"), QStringLiteral("请先选择并识别一份旧配置。"));return; }
        if (!requestNativeExit) { setResult(QStringLiteral("error"), QStringLiteral("来源已识别，但当前原生退出动作暂不可用。请重新打开导入入口后重试；配置尚未修改。"));return; }
        const QString planned = refreshTarget();
        if (planned.isEmpty()) { setResult(QStringLiteral("error"), QStringLiteral("来源已保留。请先确认下方显示的当前配置目标，再准备导入；不会猜测或写入另一份配置。"));return; }
        QString error;const QString target = finalDirectory(planned, &error);
        if (target.isEmpty() || !safeProfile(target, &error)) { setResult(QStringLiteral("error"), error.isEmpty() ? QStringLiteral("当前配置目标尚不可用，来源识别仍可继续。") : error);return; }
        const ConfigImportSourceDetection detected = detectConfigImportSources(source->text(), ConfigImportSourceKind::ConfigurationDirectory, target);
        if (detected.candidateDirectories.size() != 1) { source->clear();setResult(QStringLiteral("error"), detected.error);return; }
        prepareImport(dialog, detected.candidateDirectories.first(), target, requestNativeExit);
    });
    dialog->fitAvailableSize();
    const int bodyWidth = qMax(1, qMin(630, dialog->maximumWidth()) - 44);
    const int bodyHeight = body->hasHeightForWidth() ? body->heightForWidth(bodyWidth) : body->sizeHint().height();
    const int naturalHeight = layout->sizeHint().height() - scroll->sizeHint().height() + qMax(0, bodyHeight);
    // 预留识别结果展开后的高度（约三行），选中后不出现滚动条
    dialog->resize(qMin(630, dialog->maximumWidth()), qMin(naturalHeight + 72, dialog->maximumHeight()));
    // 首次引导：对后面的登录/昵称窗口模态，先处理导入或跳过
    if (firstRun) dialog->setWindowModality(Qt::WindowModal);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}
