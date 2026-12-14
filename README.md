<div align="center">

<img src="patch_src/ui_layer/MacLight/app-icon/client-128.png" width="96" alt="TeamSpeak Remastered 图标">

# TeamSpeak Remastered

**TeamSpeak 3 客户端的非官方重制版：深色专业界面、多服务器竖栏、卡片式书签，原有功能一个不少。**

当前版本 **3.7.13** · 作者 **@Rootkit** · Windows x64

[下载最新版本](../../releases/latest) · [更新日志](CHANGELOG.md) · [从源码构建](#从源码构建)

</div>

![主界面](docs/images/main.png)

## 这是什么

TeamSpeak Remastered 在 TeamSpeak 3 客户端（3.6.2 中文版）的基础上重做了整套界面：四栏布局、深色与浅色主题、圆形头像、语音中心、多服务器竖栏和全新的书签体验。

所有界面改动都放在独立的界面层（`ui_layer`）里。音频、网络、权限和服务器协议都没有改，服务器看到的仍是原版 3.6.2 客户端，可以照常连接任何 TeamSpeak 3 服务器。

## 界面一览

| 书签下拉菜单：悬停出现「新标签」 | 竖栏书签面板：单击即连 |
|:---:|:---:|
| ![书签下拉菜单](docs/images/bookmark-menu.png) | ![书签面板](docs/images/popover.png) |
| **书签右键菜单** | **服务器头像右键菜单** |
| ![书签右键菜单](docs/images/context.png) | ![服务器右键菜单](docs/images/rail-menu.png) |

| 书签管理：卡片网格 + 编辑面板 |
|:---:|
| ![书签管理](docs/images/bookmarks.png) |

| 关于 | 安装程序 |
|:---:|:---:|
| ![关于](docs/images/about.png) | ![安装程序](docs/images/installer.png) |

## 主要特性

**布局与外观**
- 四栏布局：左侧服务器竖栏、频道树、右侧资料栏和可拖动高度的聊天区，窗口缩放时自动适配。
- 深色 / 浅色 / 跟随系统三种主题，6 种强调色，支持自定义背景图（可调透明度和模糊）。
- 圆形头像（支持动图头像），正在说话时显示绿环；离开的用户整行变淡并显示黄色月亮。
- 语音中心：麦克风、扬声器、离开三个按钮集中在左下角。
- 「按键通话 / 语音感应」一键切换：齿轮上方的按钮单击即可切换，「● 已连接」后面显示当前模式。不需要时，可以在「设置 → 输入」页顶部的开关里关闭。
- 圆角窗口（Windows 11 上由系统绘制，无锯齿）、圆形窗口按钮、去掉对话框上无用的「?」按钮。
- 任务栏和托盘图标会随状态变化：说话、关麦、静音、离开、未连接各有角标。

**多服务器**
- 左侧竖栏为每个服务器显示一个头像（有横幅时用横幅，没有时用名称缩写）。
- 右键头像：添加到书签、重新连接、断开连接、断开其他服务器、退出此服务器。
- 主动断开后保留灰色头像，方便右键重连；退出后头像移除。

**书签**
- 菜单栏「书签」下拉：每个书签显示头像、地址和连接状态，悬停出现「新标签」按钮，中键也可以在新标签页连接。
- 竖栏书签面板：搜索书签，或直接输入地址回车连接；按文件夹筛选；卡片悬停后分成「连接 | 新标签」两半。
- 右键书签：连接 / 在新标签页中连接 / 编辑书签 / 复制地址。单击已连接的书签直接切到它的标签页。
- 书签管理改为卡片网格加右侧编辑面板，本地书签和 myTeamSpeak 同步的书签都会显示。
- 「连接」菜单会显示最近连接过的服务器。

**其它**
- 首次启动时引导从旧客户端导入身份、书签和个人设置。没有旧配置时可以直接跳过。
- 顶部菜单统一为带分组小标题的样式。

## 下载与安装

在 [Releases](../../releases/latest) 下载以下任一文件：

| 文件 | 说明 |
|---|---|
| `TeamSpeak-Remastered-3.7.13-Setup.exe` | 安装程序（推荐）。默认安装到 `%LOCALAPPDATA%\Programs\TeamSpeak Remastered`，不需要管理员权限，可选创建桌面和开始菜单快捷方式。卸载可在「设置 → 应用」中进行，也可以运行安装目录里的卸载脚本。 |
| `TeamSpeak-Remastered-3.7.13-win64.zip` | 免安装压缩包。解压后运行 `ts3client_win64.exe` 即可。 |

安装程序还支持静默安装：`Setup.exe /silent [/dir=安装位置] [/nodesktop] [/nostartmenu]`。

**关于配置**：客户端使用 TeamSpeak 3 的标准配置位置 `%APPDATA%\TS3Client`。如果本机装过官方 TeamSpeak 3，两者会共用同一份身份、书签和设置。安装和卸载都不会读取或删除这份配置。

**系统要求**：Windows 10 / 11 64 位。

## 从源码构建

源码在 [`patch_src`](patch_src) 目录，说明见 [`patch_src/README.md`](patch_src/README.md)。需要：

- Windows x64、PowerShell 5.1、Node.js
- MSVC 14.29（VS 2019 生成工具，x64）与 Windows SDK 10.0.19041
- Qt 5.15.2 msvc2019_64（qtbase、qtsvg，链接 Qt5Sql）

```powershell
# 编译界面层（MacLightUi.dll）与资源包（MacLight.rcc）
.\patch_src\ui_layer\native\Build-Native.ps1 -QtDirectory 'C:\Qt\5.15.2\msvc2019_64' -CompilerPath '<cl.exe 路径>' -EnvironmentScript '<vcvars64.bat 路径>' -OutputPath .\out\ui_layer\MacLightUi.dll
.\patch_src\ui_layer\Build-Resources.ps1 -RccPath 'C:\Qt\5.15.2\msvc2019_64\bin\rcc.exe' -OutputDirectory .\out\ui_layer

# 用已应用补丁的客户端目录生成压缩包和安装程序（只需要系统自带的 .NET Framework 4.x）
.\installer\Build-Installer.ps1 -ClientDirectory <客户端目录> -OutputDirectory .\dist
```

## 常见问题

**会不会影响连接服务器？**
不会。对外通信版本仍是原版 3.6.2，没有修改协议和版本校验。

**插件、音效包、快捷键还能用吗？**
能。菜单、设置和插件接口都沿用原客户端，界面层只改外观和布局。

**聊天消息旁边为什么没有头像？**
原客户端交给界面的聊天记录里不包含头像信息。

## 免责声明

本项目是个人制作的非官方修改版，与 TeamSpeak Systems GmbH 没有任何关联，也未获得其认可。TeamSpeak 名称、商标及原版客户端的版权均归 TeamSpeak Systems GmbH 所有。发布包中包含原版客户端程序文件，仅供学习交流。如果权利人认为本项目侵犯了其权益，请提交 Issue 联系作者，作者会及时处理。使用本软件的风险由使用者自行承担。

## 致谢

- [TeamSpeak](https://teamspeak.com)：原版客户端
- 第一语音平台（ts1.cn）：原版客户端中文汉化
- [Qt](https://www.qt.io)：界面框架
