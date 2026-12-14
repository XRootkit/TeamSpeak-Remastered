#pragma once

// 3.7.10 起：按键通话 / 语音感应一键切换（3.7.13 合并进正式版，由「设置 → 输入」标题栏开关控制）。
// 当前模式只读地取自客户端 settings.db 的 Profiles 表（默认采集配置的 vad 与 continous_transmission 两项）；
// 切换时在后台打开原“选项”窗口（完全透明），选中“输入”页的对应单选项后按“确定”，全部由原客户端应用和保存。

#include <QtCore/QString>
#include <QtGui/QColor>

class QWidget;

enum class VoiceMode { Unknown, PushToTalk, VoiceActivation, Continuous };

// 当前模式（带缓存；settings.db 变化后自动重读）
VoiceMode currentVoiceMode();
QString voiceModeName(VoiceMode mode);        // 按键通话 / 语音感应 / 持续通话
QString voiceModeShortName(VoiceMode mode);   // 按键 / 感应 / 持续
QString voiceModeHint(VoiceMode mode);        // 状态行的简短说明
QColor voiceModeColor(VoiceMode mode);        // 按键通话为强调色，语音感应为发言绿，持续通话为警示橙
// 按模式绘制的线条图标（键盘 / 声波 / 常亮麦克风）
QString voiceModeIconPaths(VoiceMode mode);

// 在按键通话与语音感应之间切换（持续通话或未知时切到按键通话）。anchor 用于在旁边显示切换结果提示
void toggleVoiceMode(QWidget *anchor);
// 正在切换中（避免重复点击）
bool voiceModeSwitching();

// 竖栏模式按钮（40×48，放在齿轮上方）与语音中心状态行的模式标签
QWidget *createVoiceModeRailButton(QWidget *parent);
QWidget *createVoiceModeStatusTag(QWidget *parent);

// 3.7.13：快捷切换开关（「设置 → 输入」页标题栏，效果图 15），默认开启，保存在皮肤设置目录 voice-mode.json。
// 关闭时竖栏按钮与模式标签隐藏，也不再读取 settings.db；立即生效。
bool voiceModeShortcutEnabled();
void setVoiceModeShortcutEnabled(bool enabled);
// 语音中心按连接状态显示模式标签（同时受快捷切换开关控制）
void setVoiceModeStatusTagConnected(QWidget *tag, bool connected);
