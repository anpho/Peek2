# 构建

## 环境要求

- Windows 10 1803 及以上（编译与运行都在 Windows 上）
- Visual Studio 2022 17.4+ 或 Visual Studio 2026
  - 工作负载：**使用 C++ 的桌面开发**
  - 单个组件：MSVC v143、适用于 Windows 10/11 的 Windows SDK、C++ ATL
- Git、.NET SDK（还原 NuGet 包时需要）
- 可选：`vcpkg`（由构建脚本自动调用）

## 编译

```powershell
# 首次编译：还原 NuGet 与 vcpkg 依赖
.\tools\build\build-essentials.cmd

# 编译整个解决方案
.\tools\build\build.ps1 -Platform x64 -Configuration Debug
.\tools\build\build.ps1 -Platform x64 -Configuration Release

# 只编译某一个工程
.\tools\build\build.ps1 -Platform x64 -Configuration Debug -Path src\modules\peek\Peek.UI.Native
```

产物：

```
x64/<Configuration>/PowerToys.exe
x64/<Configuration>/WinUI3Apps/PowerToys.Peek.UI.exe
x64/<Configuration>/WinUI3Apps/PowerToys.Peek.dll
```

## 常见问题

### `cl.exe` 报 MSB6001 / 无法启动

环境里同时存在 `http_proxy` 与 `HTTP_PROXY`（大小写不同的两个变量）时，
Visual Studio 的开发者环境会初始化失败。编译前删掉小写的那个：

```powershell
Remove-Item Env:https_proxy
Remove-Item Env:http_proxy
```

### 缺少 `v145/Microsoft.VCToolsVersion.VC.14.52.props`

Visual Studio 没有安装 C++ 工具集。安装“使用 C++ 的桌面开发”工作负载后再试。

### vcpkg 拉取依赖失败

vcpkg 需要访问 GitHub。网络受限时设置代理后再编译：

```powershell
$env:https_proxy = "http://localhost:1080"
```

### 长时间路径

源码路径超过 260 个字符时编译会失败。以管理员身份运行一次：

```powershell
.\tools\build\setup-dev-environment.ps1
```

## 打包安装器

```powershell
.\tools\build\build-installer.ps1 -Platform x64 -Configuration Release
```

安装器（WiX）位于 `installer/`，只收集原生产物，不再包含 WinAppSDK 与 WinUI3 组件。

## 代码规范

- C++20，4 空格缩进，Allman 大括号
- 分支名用 `feature/xxx`、`fix/xxx`，提交信息用祈使句
- 提交前确认 Debug 与 Release 都是 0 错误 0 警告
