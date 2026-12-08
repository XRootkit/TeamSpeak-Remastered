#pragma once

class QTextEdit;

// 保证聊天记录与资料文本在当前主题下可读：
// 对比度不足的文字颜色（多为原客户端写入消息内的深色）改为主题可读色，链接改为强调色；
// 只修改显示格式，不改文字内容、链接地址或消息结构。主题切换后自动重新检查全文。
void installReadableText(QTextEdit *edit);
