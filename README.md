# Peek2 — 文件预览工具

> 本项目基于 [Microsoft PowerToys](https://github.com/microsoft/PowerToys) 的 **Peek**：
> 只保留文件预览功能，并把界面部分完全重写为原生 **C++20 / WTL** 程序，不再依赖 .NET
> Framework、Windows App SDK 或 WinUI。

项目主页：<https://github.com/anpho/Peek2> · 项目介绍页：<https://anpho.github.io/Peek2>

在资源管理器中选中文件，按一下空格键即可预览它；再按空格键或 `Esc` 关闭预览。

<p align="center">
  <img src="docs/icon.png" alt="Peek2" width="96" height="96">
</p>

## 目录

- [功能](#功能)
- [界面](#界面)
- [快捷键](#快捷键)
- [设置](#设置)
- [与系统里的 PowerToys 并存](#与系统里的-powertoys-并存)
- [国际化](#国际化)
- [构建](#构建)
- [项目结构](#项目结构)
- [与上游 PowerToys 的对比](#与上游-powertoys-的对比)
- [已知限制](#已知限制)
- [许可证](#许可证)

## 功能

| 类型 | 说明 |
| --- | --- |
| 图片 | WIC 解码，支持 PNG / JPEG / GIF / BMP / TIFF / WEBP / ICO 等；可缩放、平移 |
| 文本 | UTF-8 / UTF-16 纯文本与代码文件，自动换行，滚轮滚动 |
| PDF | 使用系统 `Windows.Data.Pdf` 渲染，多页文档左侧显示缩略图、右侧显示整页；工具条支持左右旋转，缩放时先在 UI 线程即时重绘缓存页，清晰版在后台渲染 |
| TIFF | WIC 多帧解码，多页文档左侧显示缩略图、右侧显示整页；工具条支持左右旋转 |
| 视频 | 使用系统媒体引擎（`IMFMediaEngine`）播放，自动支持系统媒体扩展（H.265 / AV1 / VP9 等）；画面保持原始比例，窗口放大缩小时等比缩放 |
| 音频 | 同一套媒体引擎只负责出声，界面是一张卡片：左侧正方形封面（取自文件自带的封面标签，没有就用音乐图标），右侧标题 / 作者 / 专辑；底部控制条常驻，不需要把鼠标移过去 |
| Markdown | `.md` 等优先用系统 WebView2 渲染，标题、列表、表格、代码块、引用、链接、图片与 GFM 任务列表按 GitHub 风格显示；文章内锚点直接跳转，外部链接先确认再用默认浏览器打开。没有 WebView2 时回退到内置渲染器 |
| 网页 | `.html` / `.htm` 同样优先用 WebView2 渲染（会执行脚本、加载页面引用的资源）；没有 WebView2 时用内置渲染器按标题、段落、列表、表格与代码块排版，不执行 JavaScript、不加载外部资源 |
| Office 文档 | `.pptx` 等没有自绘实现，交给资源管理器使用的 Shell 预览处理器（需要系统里装有对应预览处理器，例如 PowerPoint） |
| 其他类型 | 回退到资源管理器使用的 Shell 预览处理器，其次为图标与文件信息卡片 |
| 文件管理 | 置顶预览、打开方式、删除到回收站（可二次确认） |

预览窗口**没有标题栏**：所有操作按钮都放在一条会自己浮现又会自动隐藏的浮动工具条上，
鼠标停在画面上不动时工具条会淡出，文件的名称与序号也随之显示在工具条左侧。

## 界面

```
┌────────────────────────────────────────────────┐
│                [ 预览内容 ]                     │
│                                                │
│   ┌──────────────────────────────────────┐     │  ← 浮动工具条（鼠标移入时出现）
│   │ ▤ (1/5) report.pdf  ⤢ 📌 ↺ ↻ ─ ▣ ✕ │     │
│   └──────────────────────────────────────┘     │
└────────────────────────────────────────────────┘
```

- **浮动工具条**：鼠标移入预览区域时出现在窗口顶部中央，2.5 秒没有鼠标移动后自动隐藏。
  - 左侧：应用图标、`(序号/总数)` 与文件名（文件名同时是拖动窗口的把手）。
  - 右侧：`打开方式`、`置顶`、`向左旋转`、`向右旋转`、`最小化`、`最大化/还原`、`关闭`，
    按钮都有中英文提示。旋转按钮只在当前文档可以旋转时出现（PDF、TIFF）。
- **媒体控制条**：播放视频或音频时在底部出现，包含播放/暂停、当前时间与总时长、
  进度条与 0.5x / 1x / 1.5x / 2x / 3x 倍速；单击画面可暂停。
  视频的控制条随鼠标移入移出而浮现和隐藏；音频没有画面可遮挡，控制条常驻在卡片底部。
  视频以流方式直接开播，首帧到达前画面为纯黑，不会先闪出一个“文件信息页”；
  只有解码失败时才显示文件图标与名称。
- **缩放**：按住 `Ctrl` 滚动鼠标滚轮可以放大或缩小，`Ctrl + 0` 恢复默认大小。
  图片与文档页面（PDF / TIFF）缩放时以鼠标指针所在位置为锚点，指针下面的内容不会跑动。
- **翻页**：多页 PDF / TIFF 可以用滚轮翻到上一页或下一页，页面在窗口里放得下时滚轮直接翻页；
  左侧的缩略图也可以直接点选。

## 快捷键

| 按键 | 作用 |
| --- | --- |
| `Space` | 在资源管理器中打开 / 关闭预览 |
| `Esc` | 关闭预览 |
| `←` / `→` | 切换到上一个 / 下一个文件 |
| `↑` / `↓` | 同上 |
| `Alt + ←` / `Alt + →` | 同上（备用快捷键） |
| `Delete` | 把当前文件移到回收站 |
| `Ctrl + W` | 关闭预览 |
| `Ctrl + 滚轮` | 放大 / 缩小 |
| `Ctrl + 0` | 恢复默认缩放 |
| `PageUp` / `PageDown` | 滚动文本预览 |

## 设置

点击托盘图标 → `Settings`（中文界面下是 `设置`），或直接运行：

```powershell
x64\Release\bin\Peek2.UI.exe --settings
```

| 选项 | 说明 |
| --- | --- |
| 总在最前 | 预览窗口始终位于其它窗口之上 |
| 显示任务栏图标 | 在任务栏显示预览窗口 |
| 失去焦点时关闭预览 | 焦点离开预览窗口后自动关闭 |
| 删除文件前询问 | 删除文件前弹出确认框，可勾选“不再询问” |
| 自动播放媒体文件 | 打开视频 / 音频时自动开始播放 |
| **开机时自动启动** | 登录 Windows 后自动启动，写入当前用户的 `HKCU\...\Run`，无需管理员权限 |

除“开机时自动启动”外，其余设置保存在
`%LOCALAPPDATA%\anpho\Peek2\settings.json`。

## 与系统里的 PowerToys 并存

本项目不使用上游 PowerToys 的注册表区域，两者可以同时安装，互不影响：

| 用途 | 位置 |
| --- | --- |
| 设置文件 | `%LOCALAPPDATA%\anpho\Peek2\settings.json` |
| 程序自身的注册表 | `HKCU\Software\anpho\Peek2` |
| 链接协议 | `HKCR\peek2`（`peek2://`） |
| 开机自启 | `HKCU\...\CurrentVersion\Run` 的 `anpho.Peek2` 值 |
| 事件提供程序 | `anpho.Peek2`（GUID `{EAE10ED3-5349-40D0-A76F-A87440E4F2D1}`） |

安装器也不会注册或清理上游的 MSIX 包（PowerToys 与命令面板）与上游模块的注册表项。

## 国际化

界面文字全部放在资源里，代码中不包含任何写死的文案。预览窗口和托盘程序各有一套资源：

**预览窗口**（`src/modules/peek/Peek.UI.Native`）

- `Localization.h`：`StringId` 枚举，枚举值就是字符串表中的 id。
- `Peek.UI.Native.rc`：`STRINGTABLE`，每种语言一张表（目前是英文与简体中文）。
- `Localization.cpp`：按用户的界面语言读取字符串，找不到翻译时回退到英文。

**托盘程序**（`src/runner`）

- `Resources.resx`（英文）与 `Resources.zh-Hans.resx`（简体中文）。
- `runner.vcxproj` 在编译前调用 `tools/build/convert-resx-to-rc.ps1`，
  把 resx 生成成 `resource.h` 与 `runner.rc`。**改托盘菜单文字只改 resx**，不要手改生成出来的 `.rc`。

新增语言的方法：

1. 预览窗口：在 `Peek.UI.Native.rc` 中复制一张字符串表，改成新的 `LANGUAGE 0x.., 0x..` 并填写译文。
   托盘程序：复制一份 resx 并改名（如 `Resources.ja-JP.resx`）。
2. 在 `Localization.cpp` 的 `kLanguages` 中加入该语言（语言 id、界面语言名）。
3. 文本中的占位符使用 `{0}`、`{1}`，由 `i18n::Format()` 替换。

调试时可以用环境变量强制某种语言：

```powershell
$env:PEEK_LANG = "zh-CN"
```

## 构建

### 环境要求

- Windows 10 2004（build 19041）及以上（需要在 Windows 10/11 上编译）
- Visual Studio 2022 17.4+ 或 Visual Studio 2026，安装“使用 C++ 的桌面开发”工作负载
- Windows 10/11 SDK（10.0.19041 或更高）
- Git、.NET SDK（仅还原 NuGet 包时需要）

原生依赖都随还原自动就位，不需要单独安装：

- NuGet（`Directory.Packages.props` 集中管理版本）：C++/WinRT `3.1.261203.4`、
  Windows SDK BuildTools `10.0.28000.3231`、安装器用的 WiX `6.0.2`。
- vcpkg（`vcpkg.json`，manifest 模式）：`libwebp`、`spdlog`，baseline 固定在
  `aa51188912cc6622d21fef9663697914f94e2855`。

### 编译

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

### 测量 PDF 缩放性能

PDF 缩放不再阻塞 UI 线程。设置 `PEEK_TRACE=1` 后预览一份多页 PDF 并用 `Ctrl + 滚轮` 缩放几秒，再运行：

```powershell
.\tools\benchmark\measure-pdf-zoom.ps1 -BaselineMs 500 -TargetMs 5
```

脚本读取 `%TEMP%\Peek.Native.trace.log` 中每次滚轮消息在 UI 线程上的耗时，给出平均值、P95、最大值和相对旧版同步渲染（约 500ms）的加速比。

CI 会从 `v*` tag 取版本号（去掉 `v`），用 `versionSetting.ps1 -DevEnvironment 'CI'` 写入，
再把同一个版本传给 `build-installer.ps1 -Version`，保证 exe 与安装包内部版本与 tag 一致。
跳过第 2 步时，第 4 步也要去掉 `-Version 0.1.0`。需要 Debug 构建时，把上面命令中的
`Release` 统一换成 `Debug`。产物位于 `x64\Release\`：

```
x64/Release/Peek2.exe                         # 托盘图标与热键宿主
x64/Release/bin/Peek2.UI.exe  # 预览窗口（原生，无 WinAppSDK）
x64/Release/bin/Peek2.dll     # Shell 扩展（预览处理器）
```

> **提示**：如果 `cl.exe` 报 `MSB6001`，多半是环境里同时存在 `http_proxy` 与 `HTTP_PROXY`
> 两个代理变量，编译前先删掉小写的那个。

### 发布

`.github/workflows/release.yml` 产出 `peek2.zip`（免安装）与 `peek2_setup.exe`（安装器），
有两种触发方式：

- 手动 `workflow_dispatch`：填入版本号，创建（或原地更新）一个 **draft** release，
  由维护者确认产物后手动发布；发布 draft 会顺带创建 tag。
- 推送 `v*` tag：工作流再跑一遍，用新产物刷新同名 release（`--clobber` 覆盖同名文件）。
  已经发布过的 release 不会被拉回 draft 状态。

工作流本身从不自动发布。发布说明优先取 `doc/release-notes/<tag>.md`，没有就退回一行默认文案。

## 项目结构

```
src/
  modules/peek/
    Peek.UI.Native/        预览窗口（原生 C++20 + WTL）
      FloatingToolbar.*    自动隐藏的浮动工具条
      Localization.*       本地化
      AutoStart.*          开机自启动（当前用户）
      Settings/            设置文件读写
      Preview/             各类文件的预览实现
      Shell/               资源管理器选中项读取
    peek/                  Shell 扩展：预览处理器与缩略图
  runner/                  托盘图标、模块宿主、热键
  common/                  公共库（日志、IPC、主题、版本等）
installer/                 WiX 安装器
tools/build/               构建脚本
tools/benchmark/           PDF 缩放性能测量脚本
tools/analysis/            与上游对比、图标提取等一次性脚本
doc/                       开发文档
3rd-party/wtl/             WTL 10.1
```

更多细节见 [doc/](doc/)。

| 文档 | 内容 |
| --- | --- |
| [doc/architecture.md](doc/architecture.md) | 整体结构与预览器的接口约定 |
| [doc/building.md](doc/building.md) | 构建步骤与依赖 |
| [doc/localization.md](doc/localization.md) | 如何新增界面文字 |
| [doc/upstream-changes.md](doc/upstream-changes.md) | **相对上游的变更说明**（便于回流与同步） |

## 与上游 PowerToys 的对比

上游是一个由三十多个工具组成的套件；本项目只保留其中的 Peek，并把界面部分换成了原生程序。
下表中的上游数据取自分叉前的最后一个提交（`9ddd86d`）。上游的提交历史不在本仓库里，
统计脚本在缺少该提交时会自动从上游取回，脚本见 `tools/analysis/compare_upstream.py`。

| 指标 | 上游 PowerToys | Peek2 |
| --- | --- | --- |
| 定位 | 三十多个 Windows 工具的集合 | 只做文件预览 |
| 界面技术栈 | WinUI 3 + Windows App SDK + .NET | 原生 Win32 + WTL（C++20），**不依赖 .NET** |
| 仓库文件数 | 9,868 | 391 |
| 源码体积 | 228.4 MB | 3.8 MB |
| 代码行数 | 1,424,697 | 92,177 |
| └ C# | 703,103 | 0 |
| └ XAML | 47,602 | 0 |
| └ C++ | 570,136 | 88,395 |
| 工程文件 | 400（267 个 C# + 133 个 C++） | 18（全部 C++；另有 2 个 WiX 安装器工程） |
| 功能模块 | 32 | 1（Peek） |
| NuGet 依赖 | 118 个包 | 9 个包 |
| vcpkg 依赖 | libwebp、spdlog | libwebp、spdlog |
| 源码级第三方 | 无（走 NuGet 与 vcpkg） | WTL 10.1（唯一的源码依赖） |
| 运行时依赖 | .NET 运行时 + Windows App SDK + WebView2 | 无（C++ 运行时全静态链接）；Markdown/HTML 预览优先用系统 WebView2，缺失时回退自研渲染 |
| 发布包体积 | 约 309 MB | **2.9 MB**（安装包）/ **1.7 MB**（免安装 zip） |

> 文件数与源码体积不含第三方源码目录：上游把第三方库放在 NuGet 与 vcpkg 里，没有这个目录；
> 本项目的 `3rd-party/wtl/` 是唯一的源码依赖，另有 22 个文件。

Release 构建的运行时产物共 3 个二进制、约 2.1 MB：

| 文件 | 大小 | 说明 |
| --- | --- | --- |
| `Peek2.exe` | 1.11 MB | 托盘图标与热键宿主 |
| `bin/Peek2.UI.exe` | 0.52 MB | 预览窗口 |
| `bin/Peek2.dll` | 0.47 MB | Shell 扩展（预览处理器） |

去掉 .NET 与 Windows App SDK 之后，安装包比上游小了约 **99%**，并且不再需要用户机器上
预装任何运行时。

## 已知限制

- 自研 PDF 预览目前只支持浏览与缩放，暂不支持文本选择、复制、搜索与打印。
- Markdown / 网页预览优先使用系统 WebView2（需要 WebView2 Runtime，安装时会检测并提示）。
  没有 WebView2 时回退到程序自带的渲染器：它不执行 JavaScript，也不加载外部资源，
  `HtmlRenderer` 会跳过 `script`、`style`、`head` 标签的内容；超出窗口时可滚轮滚动。
  两种渲染器都只读取本地图片（相对路径以文档所在目录为基准），不访问网络。
- `.pptx` 等 Office 文档没有自绘实现，走系统的 Shell 预览处理器：只显示处理器给出的内容，
  没有左侧缩略图，窗口也不会按页面尺寸自动调整。系统里没有对应预览处理器时只显示文件图标与信息。
- 预览处理器只能显示“当前文件夹中的文件列表”这一段内容，这是 Shell 的限制。

## 许可证

本项目基于 [Microsoft PowerToys](https://github.com/microsoft/PowerToys) 的 Peek 模块，
遵循 [MIT 许可证](LICENSE)。WTL 的许可见 `3rd-party/wtl/MS-PL.txt`。
