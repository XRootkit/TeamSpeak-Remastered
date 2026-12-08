#pragma once
#include <QtGui/QColor>
class QTextEdit;
// 只替换聊天输入光标的绘制，不处理按键、文本、选区、焦点或发送动作。
void installFrostedChatCaret(QTextEdit *editor,const QColor &color);
