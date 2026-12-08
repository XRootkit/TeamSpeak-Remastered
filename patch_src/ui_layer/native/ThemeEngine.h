#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtGui/QColor>
#include <functional>

class QObject;

// B 方案主题：深色/浅色两套色板 + 用户强调色。所有接口仅在 GUI 线程调用。
struct ThemeColors {
    bool dark = true;
    QColor frame, side, center, inspector, surface, surface2, hover, border, line;
    QColor text, text2, muted, faint, disabled, icon, iconHover, iconFill;
    QColor talk, warn, warnBg, away, awayBg, danger, dangerBg, accent, accentHover, accentPressed, accentText, selection;
};

void installThemeEngine();
const ThemeColors &themeColors();
quint64 themeRevision();
QString themeMode();                 // dark / light / system
QColor themeAccent();
QStringList themeAccentChoices();
bool setThemeAppearance(const QString &mode, const QColor &accent, QString *error = nullptr);

// 模板语法：${token}、${token/透明度0-255}、${controls}（换色后控件图片目录）
QString renderThemeTemplate(const QString &text);
// 按主题替换 SVG 中的固定颜色；variant 为图标状态目录（""、hover/、selected/、disabled/）或 control
QByteArray recolorThemeSvg(const QByteArray &svg, const QString &variant);
void watchTheme(QObject *context, const std::function<void()> &changed);

class QPainter;
class QRectF;
// 无真实头像时的字母头像：去掉“（我）”“[离开留言]”等后缀，取名字最后一个字；颜色按名字固定生成
QString avatarInitialFor(const QString &displayName);
QColor avatarColorFor(const QString &displayName);
void paintInitialAvatar(QPainter *painter, const QRectF &bounds, const QString &displayName);
