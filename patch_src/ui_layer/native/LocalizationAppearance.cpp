#include "LocalizationAppearance.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QThread>
#include <QtCore/QTranslator>
#include <QtWidgets/QApplication>
#include <array>
#include <cstring>
#include <memory>

namespace {
struct TranslationSentinel {
    const char *context;
    const char *source;
    const char *expected;
};

// 以下键值已用交付目录中的四份 QM 实际加载核验，不对用户内容做模糊匹配。
const std::array<TranslationSentinel, 17> Sentinels{{
    {"MainWindow", "&Connections", "连接(&C)"},
    {"MainWindow", "Mute Speakers/Headphones", "音箱/耳机静音"},
    {"QDialogButtonBox", "Cancel", "取消"},
    {"QDialogButtonBox", "OK", "确定"},
    {"QPlatformTheme", "Cancel", "取消"},
    {"QPlatformTheme", "OK", "确定"},
    {"QGuiApplication", "QT_LAYOUT_DIRECTION", "LTR"},
    {"PermI18n", "b_client_permissionoverview_own", "查看自己的用户权限"},
    {"teamspeak_core_error", "ts_core_error_1", "未定义错误"},
    {"QWidgetTextControl", "&Undo", "撤消(&U)"},
    {"QWidgetTextControl", "&Redo", "恢复(&R)"},
    {"QWidgetTextControl", "Cu&t", "剪切(&T)"},
    {"QWidgetTextControl", "&Copy", "复制(&C)"},
    {"QWidgetTextControl", "&Paste", "粘贴(&P)"},
    {"QWidgetTextControl", "Delete", "删除"},
    {"QWidgetTextControl", "Select All", "选择全部"},
    {"QWidgetTextControl", "Copy &Link Location", "复制链接位置(&L)"}
}};

QEvent::Type checkEventType() {
    static const auto type = static_cast<QEvent::Type>(QEvent::registerEventType());
    return type;
}

class ChineseTranslator final : public QTranslator {
public:
    ChineseTranslator() { setObjectName(QStringLiteral("maclightChineseUiTranslations")); }

    bool loadCatalogs(QString &failure) {
        const QDir directory(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("translations")));
        const std::array<const char *, 4> files{{"qt_zh_CN.qm", "lagos_zh.qm", "permissions_zh.qm", "ts_core_errors_zh.qm"}};
        for (size_t index = 0; index < files.size(); ++index) {
            catalogs[index] = std::make_unique<QTranslator>();
            if (!catalogs[index]->load(directory.filePath(QString::fromLatin1(files[index]))) || catalogs[index]->isEmpty()) {
                failure = QStringLiteral("无法加载现有中文词库：") + QString::fromLatin1(files[index]);
                return false;
            }
        }
        loaded = true;
        for (const auto &sentinel : Sentinels) {
            if (translate(sentinel.context, sentinel.source) != QString::fromUtf8(sentinel.expected)) {
                loaded = false;
                failure = QStringLiteral("现有中文词库的关键翻译与已核验内容不一致。");
                return false;
            }
        }
        return true;
    }

    bool isEmpty() const override { return !loaded; }

    QString translate(const char *context, const char *source, const char *disambiguation = nullptr, int count = -1) const override {
        if (!loaded || !context || !source) return {};
        for (const auto &catalog : catalogs) if (catalog) {
            const QString value = catalog->translate(context, source, disambiguation, count);
            // 空但非 null 的词条也是词库命中；null 才继续原客户端的翻译链。
            if (!value.isNull()) return value;
        }
        // Qt 5 的标准按钮移到了此上下文；现有 Qt 词库仍使用旧上下文。
        // 仅桥接官方标准按钮键并转发同一词库命中，不翻译任意同名用户文本。
        if (std::strcmp(context, "QPlatformTheme") == 0 && (!disambiguation || !*disambiguation) && count == -1) {
            const std::array<const char *, 18> buttons{{"OK", "Save", "Save All", "Open", "&Yes", "Yes to &All", "&No", "N&o to All",
                "Abort", "Retry", "Ignore", "Close", "Cancel", "Discard", "Help", "Apply", "Reset", "Restore Defaults"}};
            for (const char *button : buttons) if (std::strcmp(source, button) == 0)
                return catalogs[0]->translate("QDialogButtonBox", source, nullptr, -1);
        }
        // Qt 5 的文本编辑菜单改用此上下文；只桥接已核验的标准编辑和链接菜单原始键。
        // 快捷键仍由 Qt 在翻译后追加，不修改原动作、信号或用户输入内容。
        if (std::strcmp(context, "QWidgetTextControl") == 0 && (!disambiguation || !*disambiguation) && count == -1) {
            const std::array<const char *, 8> actions{{"&Undo", "&Redo", "Cu&t", "&Copy", "&Paste", "Delete", "Select All", "Copy &Link Location"}};
            for (const char *action : actions) if (std::strcmp(source, action) == 0) {
                const QString value = catalogs[0]->translate("QTextControl", source, nullptr, -1);
                return value.isNull() ? catalogs[0]->translate("QLineEdit", source, nullptr, -1) : value;
            }
        }
        return {};
    }

private:
    std::array<std::unique_ptr<QTranslator>, 4> catalogs;
    bool loaded = false;
};

class LocalizationLayer final : public QObject {
public:
    explicit LocalizationLayer(QObject *parent) : QObject(parent) {
        setObjectName(QStringLiteral("maclightLocalizationLayer"));
    }

    ~LocalizationLayer() override {
        stopping = true;
        QCoreApplication::removePostedEvents(this, checkEventType());
        if (qApp) {
            qApp->removeEventFilter(this);
            if (installed) QCoreApplication::removeTranslator(&translator);
            qApp->setProperty("maclightChineseUiReady", false);
        }
    }

    bool start() {
        QString failure;
        if (!translator.loadCatalogs(failure)) {
            qApp->setProperty("maclightChineseUiFailure", failure);
            return false;
        }
        qApp->installEventFilter(this);
        // 保留翻译直到 QApplication 销毁，避免原正常退出流程中突然切换语言。
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { stopping = true; });
        {
            QScopedValueRollback<bool> guard(reordering, true);
            installed = QCoreApplication::installTranslator(&translator);
        }
        const bool ready = installed && hasChinesePriority();
        qApp->setProperty("maclightChineseUiReady", ready);
        qApp->setProperty("maclightChineseUiRepairs", 0);
        qApp->setProperty("maclightChineseUiFailure", ready ? QString() : QStringLiteral("中文翻译优先级核验失败。"));
        return ready;
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (watched == qApp && event->type() == QEvent::LanguageChange && !reordering && !stopping && !checkQueued) {
            checkQueued = true;
            // 合并同一轮语言包变更，并在普通窗口重翻译通知前核验；不在翻译调用栈中重排。
            QCoreApplication::postEvent(this, new QEvent(checkEventType()), Qt::HighEventPriority);
        }
        return false;
    }

    bool event(QEvent *event) override {
        if (event->type() != checkEventType()) return QObject::event(event);
        checkQueued = false;
        if (stopping || QCoreApplication::closingDown() || hasChinesePriority()) return true;
        {
            QScopedValueRollback<bool> guard(reordering, true);
            if (installed) QCoreApplication::removeTranslator(&translator);
            installed = QCoreApplication::installTranslator(&translator);
        }
        ++repairs;
        const bool ready = installed && hasChinesePriority();
        qApp->setProperty("maclightChineseUiReady", ready);
        qApp->setProperty("maclightChineseUiRepairs", repairs);
        qApp->setProperty("maclightChineseUiFailure", ready ? QString() : QStringLiteral("后续语言包覆盖后，中文翻译优先级核验失败。"));
        return true;
    }

private:
    ChineseTranslator translator;
    bool installed = false;
    bool reordering = false;
    bool checkQueued = false;
    bool stopping = false;
    int repairs = 0;

    bool hasChinesePriority() const {
        for (const auto &sentinel : Sentinels) {
            if (QCoreApplication::translate(sentinel.context, sentinel.source) != QString::fromUtf8(sentinel.expected)) return false;
        }
        return true;
    }
};

QPointer<LocalizationLayer> layer;
}

bool installLocalizationAppearance() {
    if (!qApp || QThread::currentThread() != qApp->thread() || QCoreApplication::closingDown()) return false;
    if (layer) return qApp->property("maclightChineseUiReady").toBool();
    auto *created = new LocalizationLayer(qApp);
    if (!created->start()) { delete created; return false; }
    layer = created;
    return true;
}
