# SimpleTodo 待办清单

一个极简的 Windows 桌面待办清单软件。**纯 Win32 API 编写（C 语言），无任何运行时依赖**，
单个 exe 文件，专门为"后台长期运行 + 极低资源占用"设计：

| 指标 | SimpleTodo | 参考：Electron 应用 |
|------|-----------|-------------------|
| 内存占用 | 约 5–10 MB | 150–400 MB |
| 空闲 CPU | 0（纯消息驱动，无轮询） | 持续有后台活动 |
| 磁盘 | 单个 exe ≈ 1 MB | 100 MB+ |

## 功能

- 主界面只有一个 **checkList + ＋添加 按钮**
- 点击添加按钮，输入一句话即可新建待办
- 勾选复选框后：文字加**删除线**并置灰，**不会消失**
- **双击**任一待办（或右键 → 详情）打开详情窗口：
  - **详细描述**：多行文本
  - **资料链接**：可添加多条本地文件 / 文件夹路径
    - **单击链接 = 直接打开**（文件用默认程序，文件夹用资源管理器）
    - 右键链接：打开 / 移除
    - 支持滚动（链接多时）
- 右键待办：编辑 / 详情 / 删除；`Delete` 键删除，`Enter` 键开详情
- **关闭窗口 = 驻留系统托盘**（后台继续运行），托盘右键 → 显示 / 退出
- 单实例：重复双击 exe 只会唤起已有窗口
- 记住窗口位置和大小；数据**每次修改即刻保存**

## 数据存储

纯文本 UTF-8，人类可读可备份：

```
%APPDATA%\SimpleTodo\todos.txt
（即 C:\Users\<用户名>\AppData\Roaming\SimpleTodo\todos.txt）
```

## 开机自启（可选）

软件本身不写注册表，需要自启时：
1. `Win + R` 输入 `shell:startup` 回车
2. 把 `SimpleTodo.exe` 的快捷方式放进去

## 使用

把 `SimpleTodo.exe` 拷到 Windows 电脑（64 位，Win7 及以上）直接运行，无需安装。

## 从源码构建

### Windows 上（MinGW-w64）

安装 [w64devkit](https://github.com/skeeto/w64devkit) 或 MSYS2 的
`mingw-w64-x86_64-gcc` 后，双击或运行：

```bat
build.bat
```

### macOS / Linux 交叉编译

```bash
brew install mingw-w64   # 或 apt install gcc-mingw-w64-x86-64
make
```

### 运行单元测试（数据存储层，可在任意平台跑）

```bash
make test
```

## 项目结构

```
src/main.c        界面、托盘、详情编辑、链接列表控件（Win32）
src/store.c/h     数据存储层（纯 C，跨平台可测试，UTF-8 文本格式）
src/res.rc        资源：图标 + 清单（视觉样式 / Per-Monitor DPI 感知）
src/app.manifest
assets/icon.ico   程序图标
tools/gen_icon.py 图标生成脚本（无依赖）
tests/test_store.c 数据层单元测试
```
