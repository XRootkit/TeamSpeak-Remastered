#pragma once

#include <functional>

class QWidget;

// 只追加皮肤入口，不改原设置导航、标准按钮或业务信号。
bool installSettingsAppearance(const std::function<void()> &requestNativeExit = {});
void showSkinSettings(QWidget *parent = nullptr);
