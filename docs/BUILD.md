# TodoList 构建指南(Windows)

## 前置要求

- [Node.js](https://nodejs.org/) ≥ 20
- [pnpm](https://pnpm.io/)(`npm i -g pnpm` 或 `corepack enable`)
- [Rust](https://rustup.rs/) stable 工具链
- WebView2 Runtime(Windows 10/11 一般自带)
- 构建 NSIS 安装包无需额外软件,Tauri 会自动下载 NSIS

## 构建

```powershell
git clone <repo-url> todo2
cd todo2
pnpm install
pnpm tauri build
```

产物:

| 文件 | 说明 |
| --- | --- |
| `src-tauri\target\release\bundle\nsis\TodoList_0.1.0_x64-setup.exe` | NSIS 安装包 |
| `src-tauri\target\release\TodoList.exe` | 便携版单文件,免安装可直接运行 |

两个产物都内置同一个可执行文件(应用名 TodoList);安装版会注册开始菜单/卸载项,便携版适合放在任意目录(如 `C:\Tools\TodoList`)。

## 开发调试

```powershell
pnpm tauri dev
```

前端热更新;Rust 代码改动自动重编译重启。日志用 `cargo` 的输出窗口查看。

macOS / Linux 上也可以 `pnpm tauri dev` 调试大部分功能:通知走系统通知通道,「在终端打开」等特殊操作有对应平台的回退实现,与 Windows 分支用 `#[cfg]` 隔离。

## 单元测试

```powershell
cd src-tauri
cargo test
```

## MCP 冒烟测试

```powershell
cd src-tauri
cargo build
# 回到项目根目录
python scripts/mcp-smoke.py src-tauri/target/debug/todo2.exe
```

脚本会以独立 HOME 运行(不污染真实数据),顺序验证 initialize、tools/list、增查改、勾选/隐藏/恢复、提醒增删、错误处理与落盘,共 24 项断言。

## CI

`.github/workflows/build.yml`:

- push 到 `main` / `master`:构建并上传 artifact(`todo2-windows`,含安装包与便携版)
- push `v*` tag:创建 GitHub Release 并附产物

如需本地复现 CI 环境,任何 Windows 10+ 机器按上面步骤即可,无特殊依赖。
