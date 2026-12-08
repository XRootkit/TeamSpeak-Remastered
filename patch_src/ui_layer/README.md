# 状态图标与资料聊天界面层

资源命名空间为 `:/maclight`。`MacLight/icons/tree-status-map.json` 将五个树内角色绑定至 `tree-status/tree_status_*.svg`，保留原 16×16 占位与状态判断。共享状态目录保留原角色文件名及四种交互态，托盘直接解析原生角色，不添加平行状态模型。

SVG 按目标像素比绘制，并提供原生 32 像素配套素材。未发言使用低亮蓝色轮廓，发言使用绿色实心麦克风及声波；离开、关麦和静音分别为灰、橙、红。组合与权限语义保留原角色。

`ProfileChatLayout`、`CompactProfileAppearance` 与 `ConversationActions` 只管理原布局、资料呈现和新增发送入口。原文档、消息、音频控件及输入信号仍由客户端处理。`NativeAvatar`、`ConfigImport`、DPI 和音频模块没有本轮修改。

资源构建使用 `Build-Resources.ps1 -OutputDirectory <目标界面目录>`。完整构建使用上级 `Build-Patch.ps1`。运行、回退及验证限制见版本根目录说明。
