# TodoList

面向 Windows 的低占用待办事项应用(Tauri 2:Rust + WebView2,常驻内存约 20~40MB)。同时提供 MCP server,可让 agent 直接增删改查你的待办与提醒。

## 功能

- 主界面 checklist,勾选后标题显示删除线;**勾选不改变列表顺序**
- 列表**按天分组**显示分割线(今天 / 昨天 / 日期),支持**拖动排序**,可跨天拖动
- 待办**不可删除**:勾选后出现「隐藏」按钮,隐藏后从主列表消失,可在「已隐藏」标签页查看/恢复
- 每项记录创建时间、完成时间、最后编辑时间
- 点击条目展开详情,**默认只读展示**,只显示已添加的内容(描述、图片、操作、提醒)
- 详情底部「＋ 添加」按钮:添加**图片**(文件选择 / Ctrl+V 粘贴)、**链接**(点击可直接打开)、**提醒**、**文件夹**(点击在资源管理器打开)、**文件**(点击用默认程序打开)、**终端**(点击在终端中打开该文件夹;终端程序可在设置中配置 —— 自动(优先 Windows Terminal)/ Windows Terminal / 命令提示符 / PowerShell,后三项仅 Windows 生效)
- **浅色 / 深色主题**:顶栏 🌙/☀ 一键切换,设置中亦可开关,即时生效并持久保存
- 提醒:到期弹 Windows 系统通知,并置顶在应用首页;可手动关闭置顶(保留提醒历史);应用关闭期间过期的提醒会在下次启动时补发
- 托盘驻留:关闭窗口默认最小化到托盘(可改为直接退出),支持开机自启、单实例

## 数据位置

- Windows:`%APPDATA%\todolist\todos.json`(+ `images\` 目录;旧版 todo2 目录会自动改名迁移)
- macOS(开发环境):`~/Library/Application Support/todolist/`

数据为单 JSON 文件,GUI 与 MCP 进程通过文件锁 + 原子写共享同一份数据。

## 构建与开发

前置要求:Node.js ≥ 20、pnpm、Rust(stable)。详见 [docs/BUILD.md](docs/BUILD.md)。

```powershell
pnpm install
pnpm tauri dev     # 开发调试
pnpm tauri build   # 产出安装包 + 便携版 exe
```

产物:

- 安装包:`src-tauri/target/release/bundle/nsis/TodoList_*_x64-setup.exe`
- 便携版:`src-tauri/target/release/TodoList.exe`(免安装,可直接运行)

push 到 main 分支会触发 GitHub Actions 出 Windows artifact;打 `v*` tag 自动发 Release。

## MCP 接入

同一个 exe,带 `mcp` 参数即为 stdio MCP server(无头运行,与 GUI 同时使用也没问题,数据实时互通):

```json
{
  "mcpServers": {
    "todo2": {
      "command": "C:\\path\\to\\TodoList.exe",
      "args": ["mcp"]
    }
  }
}
```

ZCode 中可以把上面的 JSON 配到 MCP 设置里;Claude Desktop / Cursor 等同样适用。

提供的工具(均不删除数据):

| 工具 | 说明 |
| --- | --- |
| `list_todos` | 列出待办,filter: `active` / `checked` / `hidden` / `pinned` / `all` |
| `get_todo` | 待办完整详情 |
| `add_todo` | 新增(可带描述、提醒时间、特殊操作) |
| `update_todo` | 改标题 / 描述 |
| `check_todo` / `uncheck_todo` | 勾选 / 取消勾选 |
| `hide_todo` / `unhide_todo` | 隐藏 / 恢复 |
| `add_reminder` / `remove_reminder` | 提醒管理(时间支持 `2026-01-01 09:30` 等格式) |
| `dismiss_pin` | 关闭首页置顶提醒 |
| `add_action` | 添加操作(openFolder / openFile / openTerminal / openLink;界面以「链接」呈现,点击可运行) |

## 架构速览

```
src/            Svelte 5 前端(Runes,单页)
src-tauri/src/
  store.rs      数据模型 + 文件锁(fd-lock)+ 原子写
  commands.rs   Tauri IPC 命令(含打开终端等平台分支)
  reminders.rs  提醒调度(tokio sleep,无轮询空转)+ 系统通知 + 置顶
  watcher.rs    todos.json 文件监听(MCP 写入实时同步到 GUI)
  mcp.rs        rmcp stdio server(官方 Rust SDK)
  lib.rs        托盘 / 单实例 / 插件 / 模式分发
```

应用以「check → 显示隐藏按钮 → 隐藏到隐藏列表」替代删除,所有时间戳持久化在 `todos.json`。
