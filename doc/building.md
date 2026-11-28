# 构建

## 环境要求

- Windows 10 1803 及以上（编译与运行都在 Windows 上）
- Visual Studio 2022 17.4+ 或 Visual Studio 2026
  - 工作负载：**使用 C++ 的桌面开发**
  - 单个组件：MSVC v143、适用于 Windows 10/11 的 Windows SDK、C++ ATL
- Git、.NET SDK（还原 NuGet 包时需要）
- 可选：`vcpkg`（由构建脚本自动调用）

## 编译

下面是一条与发布工作流一致、可在本地直接复制的 Release 构建路径（PowerShell，在仓库根目录执行）：

```powershell
# 1. 还原依赖，并构建托盘程序（runner）与预览窗口（Peek.UI.Native）
.\tools\build\build-essentials.cmd

# 2.（可选）指定版本；不执行则用 src\Version.props 中的当前值
.\tools\build\versionSetting.ps1 -versionNumber 0.1.0 -DevEnvironment 'Local'

# 3. 构建整个解决方案（含 Shell 扩展）
.\tools\build\build.ps1 -Platform x64 -Configuration Release

# 4. 构建安装器（若第 2 步设了版本，这里传同一个值；否则去掉 -Version）
.\tools\build\build-installer.ps1 -Platform x64 -Configuration Release -Version 0.1.0 -Force -SkipBuild

# 5. 打包发布文件（peek2.zip 与 peek2_setup.exe，输出到 artifacts\release）
.\tools\build\package-release.ps1 -Platform x64 -Configuration Release
```

CI 会从 `v*` tag 取版本号（去掉 `v`），用 `versionSetting.ps1 -DevEnvironment 'CI'` 写入，
再把同一个版本传给 `build-installer.ps1 -Version`，保证 exe 与安装包内部版本与 tag 一致。
跳过第 2 步时，第 4 步也要去掉 `-Version 0.1.0`。

只编译某一个工程时可以单独指定 `-Path`，例如：

```powershell
.\tools\build\build.ps1 -Platform x64 -Configuration Release -Path src\modules\peek\Peek.UI.Native
```

产物位于 `x64\Release\`：

```
x64/Release/Peek2.exe
x64/Release/WinUI3Apps/PowerToys.Peek.UI.exe
x64/Release/WinUI3Apps/PowerToys.Peek.dll
x64/Release/PowerToys.Interop.dll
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

构建脚本已在公共 MSBuild 参数里统一传入 `/p:SkipLongPathsCheck=true`，正常构建不需要
再设置注册表。若直接在 Visual Studio 里编译仍被该守卫拦住，可以传入
`/p:SkipLongPathsCheck=true`，或以管理员身份运行一次：

```powershell
.\tools\build\setup-dev-environment.ps1
```

## 打包安装器

上面的第 3、4 步已经完成安装器构建与发布包打包，无需重复执行。
安装器（WiX）位于 `installer/`，只收集原生产物，不再包含 WinAppSDK 与 WinUI3 组件。

## 代码规范

- C++20，4 空格缩进，Allman 大括号
- 分支名用 `feature/xxx`、`fix/xxx`，提交信息用祈使句
- 提交前确认 Debug 与 Release 都是 0 错误 0 警告
