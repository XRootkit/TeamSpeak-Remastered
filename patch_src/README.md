# 界面补丁源码（3.7.13）

主程序只替换图标资源（`Build-ClientIcon.ps1` + `ClientIconResources.cs`，业务代码逐字节校验不变）；其余改动在独立界面层 `ui_layer`。

## 主要源码

- `ui_layer/native/WorkspaceLayout.cpp`：B 方案四栏布局（服务器竖栏、频道侧栏、聊天、资料栏）、语音中心、资料栏头像区。只移动原控件位置，原控件、文档、信号和动作保持不变；资料面板随原服务器视图同步销毁。
- `ui_layer/native/ThemeEngine.cpp`：深色/浅色色板、强调色、样式模板替换、SVG 图标与控件图片换色、字母头像。设置保存在皮肤设置目录的 `appearance.json`。
- `ui_layer/native/UserListAppearance.cpp`：频道树行绘制（平面选中行、圆形头像、说话绿环）。
- `ui_layer/native/BackgroundAppearance.cpp`：自定义背景（频道树、资料、聊天三区共用一张铺图，带暗化层）。
- `ui_layer/native/SurfaceAppearance.cpp`、`ConversationActions.cpp`、`SettingsAppearance.cpp`：菜单与提示框表面、发送按钮、外观设置窗口的主题化。
- `ui_layer/native/BookmarkAppearance.cpp`（3.7.6）：菜单栏图标层与去助记字母（方案 A）、书签管理卡片网格与右侧编辑面板（方案 B）。只隐藏并驱动原书签窗口的控件与模型，保存、删除、连接仍走原客户端逻辑。文件夹判断不要读取模型角色 257（实测会使原客户端崩溃）。
- `ui_layer/native/BookmarkData.cpp`（3.7.7）：书签数据与连接记录。书签列表以原“书签”菜单为准（含已同步书签），地址只读查询 `settings.db` 的 `ProtobufItems` 表，只解析书签类型（外层字段 6 为 0），身份等其它类型一律不读取内容；“最近连接”存于皮肤设置目录 `recent-servers.json`。依赖 `Qt5Sql`（客户端自带 `Qt5Sql.dll` 与 `sqldrivers\qsqlite.dll`）。
- `BookmarkAppearance.cpp`（3.7.7）：书签窗口同时读本地树 `localTreeView` 与已同步树 `remoteTreeView`；在书签窗口 Show 事件中同步改版，避免闪旧布局；下拉菜单统一加分组小标题，书签菜单为富菜单行（头像、地址、连接状态），“连接”菜单加“最近连接”。
- `WorkspaceLayout.cpp`（3.7.7）：服务器右键菜单（添加到书签 / 重新连接 / 断开连接 / 断开其他服务器 / 退出此服务器）、断开保留灰色头像、退出移除头像；竖栏书签按钮弹出书签面板 `BookmarkPopover`。
- 书签“在新标签页中连接”（3.7.8）：`BookmarkData.cpp` 的 `connectBookmark(id, true)` 向原书签菜单（`com::teamspeak::ui::BookmarksMenu`）发出中键信号 `triggeredMiddle(QAction*)`，由原客户端在新标签页连接；`editBookmarkById` 发出原信号 `editBookmark(QAction*)` 后由书签窗口外观展开编辑面板；`execBookmarkMenu` 为下拉行与面板卡片共用的右键菜单。`openBookmark` 对已连接的书签只切换标签。
- `ConfigImport.cpp` + `SettingsAppearance.cpp`（3.7.7）：新客户端接受许可协议后，在 myTeamSpeak 登录框之前先弹出“导入旧配置”引导（按钮为“跳过”）。
- `WorkspaceLayout.cpp` 中的 `RailServerButton` / `ServerRail`（3.7.6）：服务器头像悬停 ×、右键菜单、掉线灰色头像；关闭标签调用原 `ServerViewManager::onCloseTabButton(QWidget*)`，重连调用原 `onAutoreconnect()`。
- `ui_layer/native/DevProbe.cpp`：开发期测试探针，只在构建前设置环境变量 `MACLIGHT_DEV_PROBE` 时编入；正式构建（`Build-Patch.ps1`）不要设置该变量。注意：探针的 `trigger` 直接触发菜单动作，书签窗口已打开时再次 `trigger 管理书签` 会让原客户端崩溃（真实菜单点击不会），复测请用 `openmenu` + `menupick`。`wclick <对象名> <提示前缀> x y left|middle|right|hover` 向富菜单行（`MacLightRichMenuRow`）或面板卡片（`MacLightBookmarkTile`）发送真实鼠标事件。
- 窗口状态（3.7.9）：`PresentationLayout.cpp` 在主窗口首次显示时用皮肤设置目录的 `window-state.json`（Qt `saveGeometry`，含位置、大小与最大化）恢复窗口；没有记录时才用默认尺寸。窗口移动、缩放、最大化/还原后约 0.6 秒保存，关闭与退出时立即保存。
- 菜单首次弹出宽度（3.7.9）：`BookmarkAppearance.cpp` 的 `fitMenuAfterShow` 在菜单弹出后核对窗口宽度与布局建议宽度，窗口偏窄时补齐（首次弹出时样式尚未生效，窗口会比菜单项窄，右侧被切掉）。
- 聊天标签（3.7.9）：`WorkspaceLayout.cpp` 对 `ChatTabWidget` 关闭滚动按钮、文字右侧省略，标签放不下时均匀缩短，不再出现半截标签与 ‹ › 箭头。探针新增 `grabmenu <名>`：按真实屏幕像素截取可见菜单并输出菜单尺寸、建议尺寸与各富行宽度。
- 标题栏闪烁（3.7.11）：`UiLayer.cpp` 的 `frameProc` 在 `WM_ENTERSIZEMOVE` 时打上 `TS3MacLightSizeMove` 标记并隐藏按钮浮层（`TS3MacLightCaptionSurfaceV12`），拖动期间由 `paintCaption` 直接绘制，`WM_EXITSIZEMOVE` 后重画并恢复浮层；`WM_SETICON` / `WM_SETTEXT` 处理期间临时去掉 `WS_VISIBLE` 并用 `captionRedrawLocked` 暂停自绘，阻止系统原生标题栏闪现。`WorkspaceLayout.cpp` 的 `ElidedStatusLabel` 让昵称与状态文字右侧省略；离开提醒条稳定约 0.4 秒后才显示。探针新增 `evcount start|stop N` 与 `geo <对象名>`。
- `ui_layer/native/VoiceMode.cpp`（3.7.10 个人定制）：按键通话 / 语音感应一键切换。当前模式只读查询 `settings.db` 的 `Profiles` 表（`DefaultCaptureProfile` 与 `Capture/<配置名>/PreProcessing` 中的 `vad`、`continous_transmission`）；切换时触发原“选项”动作，在 `OptionsDialog` 的 Show 事件中设为全透明，点击原单选项 `radioButtonPTT` / `radioButtonVAD` 后按原“确定”。竖栏按钮 `MacLightVoiceModeButton` 在 `WorkspaceLayout.cpp` 的 `ServerRail` 中放在齿轮上方；语音中心状态行的模式标签 `MacLightVoiceModeTag` 只在已连接时显示。
- 切换自我恢复（3.7.12）：`VoiceModeSwitcher` 超过 5 秒未完成自动作废；进行中再点提示「正在切换，请稍候」；残留的透明 `OptionsDialog` 先恢复不透明再取消关闭；`OpacityGuard` 在选项窗口隐藏时恢复透明度；4 秒后仍透明则显示窗口并提示手动切换。`VoiceModeStatusTag` 按宽度收缩（标签 + 说明 → 仅标签 → 仅图标）。
- 快捷切换开关（3.7.13，效果图 15）：定制功能合并进正式版。`VoiceMode.cpp` 的 `ShortcutHeaderInstaller` 在原 `OptionsDialog` 显示时向标题栏 `HeadlineLabel` 加入开关 `MacLightVoiceModeShortcut`，位于右侧原图标左边，只在含 `radioButtonPTT` 的「输入」页显示（跟随顶层 `QStackedWidget::currentChanged`）。默认开启，状态保存在皮肤设置目录 `voice-mode.json`（`shortcutEnabled`）；关闭时竖栏按钮与模式标签隐藏，且不再读取 `settings.db`。`setVoiceModeStatusTagConnected` 统一处理“已连接且开关开启”时显示标签。
- 最小化恢复（3.7.13）：`UiLayer.cpp` 在 `SC_MINIMIZE` / `SIZE_MINIMIZED` 时销毁按钮浮层并设置 `TS3MacLightRestoreHold`，窗口恢复（`WM_WINDOWPOSCHANGED` 且非最小化、可见）后 350ms 再重建，避免系统在展开动画前先显示浮层。
- 离开提醒条（3.7.13）：`updateNotice` 改为首次切换立即生效，0.4 秒内的后续切换合并处理；语音中心监听原动作 `QAction::changed` 立即刷新。
- 新窗口闪烁（3.7.13）：`UiLayer.cpp` 的全局事件过滤器在顶层窗口的 `QEvent::Show`（早于原生窗口显示）中立即调用 `prepareFrame` 接管标题栏，且放在 MacLight* 控件跳过判断之前；`SettingsAppearance.cpp` 在 `OptionsDialog` 的 Show 中同步执行 `attach()` 与 `FooterPlacement::placeNow()`。测试工具 `Watch-FrameTakeover.ps1`（测试工具目录）按毫秒比较窗口可见与 `TS3MacLightFrame` 属性出现的先后。
- 切换方向（3.7.13）：`VoiceModeSwitcher::operate` 以选项窗口中 `radioButtonPTT` 的实际勾选决定目标模式；`currentVoiceMode` 只在读取成功后记录 settings.db 时间，失败时下次重试。
- 新窗口白一下（3.7.13）：
  - `FrostedMotion.cpp` 的 `MotionEffect::draw`：窗口底色透明时，改用应用调色板的 `QPalette::Window`（即主题 frame 色）铺底，不再用固定近白色 (247,248,250)。
  - `UiLayer.cpp` 的 `cloakUntilPainted`：在顶层窗口的 Show 事件中用 `DWMWA_CLOAK` 隐藏窗口，`FirstPaintReveal` 在第一次 Paint 后的下一轮、Hide 时，或最迟 300ms 后取消隐藏。主窗口、Popup/ToolTip/SplashScreen/QMenu 不处理。
  - 注意：Qt 在发 Show 事件前已经设置 `WA_WState_Visible`，判断窗口是否已在屏幕上必须用 `IsWindowVisible(hwnd)`，不能用 `isVisible()`。
  - 测试工具 `Watch-WhiteFlash2.ps1`（测试工具目录）用 `GetWindowDC` + `BitBlt` 从窗口自身表面取像素。`PrintWindow` 会让窗口重新绘制，看不到真实的白底，不能用来测这个问题。
- `ui_layer/MacLight/main.qss`、`chat.css`：样式模板，`${token}` 与 `${token/透明度}` 在运行时按主题替换。
- `ui_layer/native/StatusBadgeIcons.cpp`：任务栏与托盘状态图标（黑三底图 + 状态角标）。`ReadableText.cpp`：聊天与资料文字的可读性修正。
- `ui_layer/MacLight/app-icon/`：软件图标（黑二）矢量源 `client.svg`，`Build-AppIcon.ps1` 由它生成各尺寸 PNG 与 `client.ico`。
- `payload/`：3.7.13 的四个文件；`baseline_previous/`：用于还原的 3.7.12 对应文件；`patch-manifest.json`：两组文件的 SHA256。

`Build-DpiManifest.ps1`、`Build-UserConfigDefault.ps1` 等为早期版本修改主程序时的源码，本版未使用，保留备查。

## 重建

需要 Windows x64、PowerShell 5.1、Node.js、MSVC 14.29（VS 2019 生成工具，x64）与 Windows SDK 10.0.19041、Qt 5.15.2 msvc2019_64（qtbase + qtsvg，链接 Qt5Sql）。构建前退出本版客户端：

```powershell
.\patch_src\Build-Patch.ps1 -QtDirectory 'C:\Qt\5.15.2\msvc2019_64' -CompilerPath 'C:\BuildTools\VC\Tools\MSVC\14.29.30133\bin\Hostx64\x64\cl.exe' -EnvironmentScript 'C:\BuildTools\VC\Auxiliary\Build\vcvarsall.bat'
```

脚本依次编译界面 DLL 与资源包到临时目录，复制到 `payload/`，以上一版 `Patch_20261213_v3.7.12` 为还原基线并据其主程序重建图标资源（也可用 `-BaselineDirectory` 指定），写入清单并应用到 `teamspeak_3.7.13`，并生成 `teamspeak_3.7.13.tar`。`vcvarsall.bat` 需要 `vswhere.exe`，脚本会自动把 Visual Studio Installer 目录加入 PATH。

下一个版本请新建 `Patch_<当天日期>_v3.7.14`，并同步修改 `ui_layer/MacLight/skin-version.json`、`Build-Patch.ps1` 中的运行目录名与版本号。
