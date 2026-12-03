# 相对上游的变更说明

本文件说明 **Peek2**（<https://github.com/anpho/Peek2>）相对 **Microsoft PowerToys** 做了什么改动，
方便上游维护者评估、挑选与回流。

- **分叉基线**：`microsoft/PowerToys` 的 `9ddd86d`（*Shut down WinUI cleanly when quitting the startup warning*，PR #52367）——该提交在**上游仓库**里，不在本仓库中
- **本仓库提交数**：33（全部在本仓库内，不含上游历史）
- **改动目标**：把 Peek 模块的界面换成原生实现；去掉其余 31 个模块；产物与上游完全分离

---

## 0. 一句话概览

| 维度 | 上游 | Peek2 |
| --- | --- | --- |
| 仓库文件数 | 9,868 | 422 |
| 源码体积 | 228.4 MB | 3.9 MB |
| 代码行数 | 1,424,697 | 92,100 |
| └ C# / XAML | 703,103 / 47,602 | **0 / 0** |
| └ C++ | 570,136 | 88,318 |
| 功能模块 | 32 | 1（Peek） |
| 运行时依赖 | .NET + Windows App SDK + WebView2 | 无（C++ 运行时全静态链接） |
| 发布包 | 约 309 MB | **2.9 MB**（安装包）/ 1.6 MB（免安装） |

> 统计口径见 `tools/analysis/compare_upstream.py`（上游基线不在本仓库，脚本会自动取回）。

---

## 1. 可以回流上游的改动

这一节的改动**不依赖** Peek2 的命名与模块裁剪，技术上是自洽的，可以单独 cherry-pick 回上游。

### 1.1 预览窗口原生化

**提交**：`54981a4` *Convert Peek UI to native C++20 and WTL*

| 内容 | 路径 |
| --- | --- |
| 新增 | `src/modules/peek/Peek.UI.Native/`（约 60 个文件，C++20 / WTL 10.1） |
| 新增 | `3rd-party/wtl/`（唯一的源码级第三方依赖，MIT / MS-PL） |
| 删除 | 261 个 `.cs`、15 个 `.xaml`、13 个 `.csproj`（Peek 的 .NET UI 与 `Common.UI`、`ManagedCommon` 等） |
| 修改 | `src/modules/peek/Peek.UI.Native/Peek.UI.Native.vcxproj`（由 .NET 工程改为 C++ 工程） |

原生实现包含：预览窗口、设置窗口、悬浮工具条、媒体控制条、键盘钩子、资源文件、本地化、
双缓冲绘制、Per-Monitor-V2 DPI 感知。

**影响面**：去掉 .NET 与 WinAppSDK 依赖后，Peek 侧的运行时依赖归零。

> `54981a4` 是**首个**可用的原生版本，代码结构还带着 .NET 移植的痕迹；
> 最终的形态由 `e860fc3`（见 1.5）重写。回上游时建议**直接取重写后的版本**，
> 而不是逐个 cherry-pick 中间的修补。

### 1.2 文档预览（PDF / TIFF）

**提交**：`b92d4ef` *Zoom previews with Ctrl + wheel and show documents with a thumbnail strip*

新增 `src/modules/peek/Peek.UI.Native/Preview/` 下的文档预览器：

- `PdfPreviewer.*` —— 用系统的 `Windows.Data.Pdf` 渲染页面
- `TiffPreviewer.*` —— 用 WIC 解码并缩放多帧
- `PagedPreviewer.*` —— 分页文档的公共逻辑：页面矩形计算、缩略图条、滚动

多页文档左侧带缩略图条，可直接跳页。

### 1.3 缩放

**提交**：`b92d4ef`、`11916bd`

`Ctrl + 滚轮` 缩放、`Ctrl + 0` 复位、普通滚轮翻页。页面按 **2 倍显示尺寸** 渲染，
放大后仍然清晰；缩放时画面不闪烁（见 1.6）。

### 1.4 媒体播放

| 提交 | 内容 |
| --- | --- |
| `c3363d5` | 用 Media Foundation 播放音视频 |
| `2680ce9` | 改用系统媒体引擎 `IMFMediaEngine`，并修正空格键的预览资格判断 |
| `41f6431` | 悬浮播放控件（进度、播放/暂停、音量、全屏） |
| `4154068` | 首帧渲染前先显示文件图标与名称；窗口缩放时保持视频原始比例 |

新增文件：`Preview/MediaEngineApi.h`、`Preview/MediaPreviewer.*`、`Preview/MediaControlBar.*`。
用系统解码器，因此 H.265 / AV1 等格式直接可用，不需要额外打包解码器。
`4154068` 还让媒体引擎的窗口按视频宽高比居中摆放，画面不会被拉伸成窗口的形状。

### 1.5 悬浮工具条与本地化

**提交**：`e860fc3` *Hide the title bar behind a floating toolbar, add localization and auto start*

这条提交同时做了两件事：

1. **重写**整套原生实现（删除旧的 10 个 `.cpp` 再重新写）——最终形态的来源；
2. 顺带清理**服务于整套套件**的工具：`.claude/`、`.config/`、`.github/` 的模板与 issue 模板、
   `tools/BugReportTool/`、`tools/module_loader/`。

其中与 Peek 相关的功能是：

- 标题栏藏进悬浮工具条（鼠标靠近时浮现）
- 中英文双语言：字符串表在 `Peek.UI.Native.rc`，`Localization.h` 提供 `StringId` 映射
- 开机自启：写入 `HKCU\...\CurrentVersion\Run`，不需要管理员权限

### 1.6 绘制不闪烁、窗口无边框

**提交**：`222d0cc` *Draw the preview without flicker and without a frame around the window*

- 双缓冲：`PreviewHost` 用离屏 32-bpp DIB 绘制，新位图就绪前保留旧的
- 去掉窗口边框：用 `DWMWA_BORDER_COLOR = DWMWA_COLOR_NONE` 关闭 DWM 边框，
  **保留系统阴影**（没有自己画阴影）
- 缩放过程中画面不闪

### 1.7 窗口尺寸跟随内容 ★

**提交**：`11916bd` *feat: size the preview window after its content*

这是行为上最值得上游注意的一条：**预览窗口的大小由内容决定**。

改动前：窗口是固定尺寸，页面被画在比它更大的画布里，多出来的部分表现为页面四周的**黑边**；
而且窗口的长宽比与内容无关，竖着的文件会放进横着的窗口。

改动后：

1. 预览器报告自己的**自然内容尺寸**（`ContentSize()`）与**固定界面尺寸**（`ChromeSize()`，
   即左侧缩略图条，它不随内容缩放）；
2. `IPreviewer::FitToArea(available)` 把内容**等比**缩放进可用区，返回客户区尺寸；
3. 窗口用这个尺寸开，于是内容恰好铺满，长宽比天然保持。

宽高用**同一个**缩放系数，所以比例不可能被破坏；内容超屏则等比缩小，超小则放大到最小可用尺寸。

> 顺带修掉了旧 `ClampToMonitor` 的问题：它把工作区固定取 0.8 并且宽高各自 clamp，会破坏长宽比。

**涉及文件**：`Preview/IPreviewer.h`、`Preview/PagedPreviewer.*`、`Preview/PdfPreviewer.*`、
`Preview/ImagePreviewer.*`、`Preview/MediaPreviewer.h`、`Preview/ShellThumbnailPreviewer.h`、
`Preview/PreviewHost.*`、`PeekWindow.cpp`、`pch.h`

### 1.8 缩略图条的留白

**提交**：`11916bd`（含在尺寸模型里）、后续微调

缩略图条原先上下贴边，现在上、下、左、右都有内边距（96dpi 基准 12px）。
绘制起点与滚动范围的计算必须一致，否则滚到底时底部留白会差一个间距——两处已同步。

### 1.9 安装器去掉 WebView2 运行时

**提交**：`41d9f36` *Add native Peek chrome, shell preview hosts, and .NET-free installer*

界面全部是原生 Win32 控件，从不显示网页，因此安装器不需要再安装 **WebView2 运行时**。
去掉之后安装包从 4.6 MB 降到 2.9 MB。

同时删除 `installer/.../WinAppSDK.wxs`（不再有 Windows App SDK 运行时要装）。

### 1.10 安装器构建零警告

**提交**：`9950e9c` *fix: build the installer without warnings*

- `SilentFilesInUseBAFunction.vcxproj` 的 `<ProjectName>` 原本是上游复制来的同名错误值，
  与 CustomActions 项目撞名导致中间目录冲突（MSB8028）→ 改为与 `TargetName` 一致
- 终止脚本用 `DetectCondition="0"` 显式声明总是运行，消除 WIX1161

### 1.11 修复空格键的预览资格判断

**提交**：`2680ce9`

在文件资源管理器里按空格时，只有选中的是**可预览类型**才会弹出预览窗口。
原生实现里重新实现了一遍判断逻辑。

### 1.12 Markdown 与网页预览 ★

**提交**：`fcbb092` *feat: show markdown and web pages as documents*

此前 `.md` / `.html` 被文本预览器先接管，只显示文件源码；现在由程序自带的渲染器
按排版后的文档显示：

- `Preview/MarkdownToHtml.*`：把 Markdown 转成 HTML；
- `Preview/HtmlRenderer.*`：用界面字体绘制标题、段落、列表、表格、代码块、引用与图片；
- `Preview/HtmlPreviewer.*`：承载上面的渲染结果，内容超出窗口时可滚轮滚动；
- `Preview/TextFile.*`：把文本读取与编码探测（UTF-8 / UTF-16 BOM）抽成公共函数。

它不是完整的浏览器引擎：**不执行 JavaScript、不加载外部资源**，`script`、`style`、`head`
标签的内容会被直接跳过。窗口尺寸仍按内容计算。

### 1.13 最小预览尺寸与信息字体

**提交**：`2e4604f` *feat: make the preview bigger and show the information with the font of the interface*

- 小文件的最小可用预览窗口调大，不再显得局促；
- 回退预览里的文件信息原先使用系统位图字体（内存设备上下文没有选入字体），
  现在改用界面字体绘制。

### 1.14 滚轮翻页

**提交**：`bbc639a` *feat: turn the pages of a document with the wheel*

多页 PDF / TIFF 在页面放得下时滚轮无处可滚，此前表现为“滚轮没有反应”；现在滚到边界后
滚轮会翻到上一页或下一页。

---

## 2. 只属于本分支的改动（不适合回流）

这一节的改动与上游的产品形态绑定（单模块、单独分发、独立命名），回流上游没有意义。

### 2.1 改名 Peek2

**提交**：`7e25b23` *feat: rename the program to Peek2 and use the new icon*、
`2edeec1` *refactor: rename the installer to Peek2*、`e09353e` *feat: point the program at the repository of Peek2*

| 对象 | 改前 | 改后 |
| --- | --- | --- |
| 托盘程序 | `PowerToys.exe` | **`Peek2.exe`** |
| 预览窗口 | `Peek2.UI.exe` | 从 `PowerToys.Peek.UI.exe` 改名 |
| 安装器工程 | `PowerToysSetupVNext/` 等 | `Peek2SetupVNext/`、`Peek2SetupCustomActionsVNext/` |
| 安装包 | `PowerToysUserSetup-…` | `Peek2UserSetup-…` |
| 版本资源 | ProductName=PowerToys | ProductName=**Peek2** |
| 安装目录 | `PowerToys` | **`Peek2`** |
| 厂商 | `Microsoft Corporation` | **`anpho`** |
| UpgradeCode | 上游 GUID | **全新 GUID**，与上游的升级路径彻底分离 |
| 图标 | 上游图标 | 根目录 `icon.png` 生成的两个 .ico，放在 `Peek2.exe` 同级目录 |

关于对话框与设置窗口里写明「基于 PowerToys Peek」，说明来源。
安装器向导的图片（banner / dialog / logo）原先仍是上游徽标，`d74220b`
改用本项目的图标，并由 `tools/build/make-installer-images.py` 生成，便于换图标后重新制作。

### 2.2 注册表迁到 anpho 名下 ★

**提交**：`5e97990` *refactor: keep the registry of the program out of the one of the upstream*

本项目**不使用上游的注册表区域**，因此可以与系统里安装的 PowerToys 并存而不互相干扰。

| 用途 | 上游 | Peek2 |
| --- | --- | --- |
| 程序自身 | `Software\Classes\PowerToys`、`Software\Microsoft\PowerToys` | `Software\anpho\Peek2` |
| 链接协议 | `powertoys://` | `peek2://`（注册表 `HKCR\peek2`） |
| 设置文件 | `%LOCALAPPDATA%\Microsoft\PowerToys\…` | `%LOCALAPPDATA%\anpho\Peek2\…` |
| 开机自启值名 | `PowerToys.Peek` | `anpho.Peek2`（**Run 键本身不动**，它是 Windows 系统区） |
| 应用标识（AUMID） | `Microsoft.PowerToysWin32` | `anpho.Peek2` |
| 事件提供程序 | `Microsoft.PowerToys` + 上游 GUID | `anpho.Peek2` + 自己的 GUID `{EAE10ED3-5349-40D0-A76F-A87440E4F2D1}` |

**保持不变的 Windows 系统区**（所有程序共用，不能挪）：
`CurrentVersion\Run`、`Themes\Personalize`、`CurrentVersion\PreviewHandlers`、
`CurrentVersion\Uninstall`、`Explorer\DontShowMeThisDialogAgain`、`Windows NT\CurrentVersion`。

事件提供程序必须换 GUID：ETW 会把提供程序写进 `WINEVT\Publishers`，沿用上游的 GUID 会覆盖上游的注册。

> **此后又移除了组策略支持**（`10107a7`）：Peek2 是单人使用的程序，上游的策略规则没有用途，
> 而且策略原本从 Microsoft 的注册表位置读取，会与上游共享区域。runner、预览窗口与安装器里的
> 策略读取、`src/common/GPOWrapper/` 整个工程、相关的 `gpo.h` 与安装器动作均已删除；
> 因此不再有 `SOFTWARE\Policies\anpho\Peek2` 或 `PowerToys.GPOWrapper.dll`。

### 2.3 安装器不再碰上游的产物

**提交**：`5e97990`

原安装器会调度自定义动作去**注册 / 卸载上游的 MSIX 包**
（`Microsoft.PowerToys.SparseApp_8wekyb3d8bbwe` 与命令面板的 MSIX），卸载时还会清理
**上游模块的注册表**（ImageResizer / FileLocksmith / PowerRename / NewPlus 的哨兵项）。
本项目没有这些东西，这些动作已从 `Product.wxs` 的序列与声明中移除。

### 2.4 只保留 Peek 模块

**提交**：`9893c2d` *Trim PowerToys to Peek-only module*

删除其余 31 个模块及其 .NET 代码；`src/modules/` 只剩 `peek` 与 `interface`。
`src/common/` 保留的是 native 程序真正用到的部分（notifications、updating、logger、共享 IPC 源码等）。

### 2.5 移除仓库里用不到的部分

**提交**：`21280d2` *chore: remove the parts of the repository the project does not use*

`.NET` / CmdPal / Monaco 相关的 props、组策略模板、失效的 `setup-dev-environment` 步骤、
WTL 的压缩包（早已解压）等。

### 2.6 CI 与 Landing page

**提交**：`b5c98b5` *ci: publish the release files when a tag is pushed*、
`43acf92` *docs: add a landing page for the project*、
`199924c` / `72864c6` / `b673309` / `7bcb6fa` / `781ff44`（文档）

- 推送 `v*` tag → 从 tag 取版本号（去掉 `v`）写入 exe 与安装包 → 构建 Release → 产出 `peek2.zip` 与 `peek2_setup.exe` → 发布到 GitHub Release
- `docs/` 是 Landing page，由 `pages.yml` 发布到 GitHub Pages
- `tools/analysis/` 里有对比上游的统计脚本、修剪历史的脚本、提取图标与生成安装器图片的脚本
- `7bcb6fa`（*docs: tell what the preview can show now*）更新 README 中预览器当前能显示的内容；
  `781ff44`（*docs: describe the changes against the upstream*）新增本文件

### 2.7 构建脚本跟随模块裁剪

**提交**：`9cad270` *fix: build the projects that the repository holds*

`tools/build/build-essentials.ps1` 此前仍还原并构建早已删除的 .NET 设置界面工程，
CI 在该处因工程不存在而失败。改为只构建仓库实际持有的托盘程序与预览窗口
（`src/runner/runner.vcxproj`、`src/modules/peek/Peek.UI.Native/Peek.UI.Native.vcxproj`）。

### 2.8 安装器依赖说明

**提交**：`f28686f`

`BaseApplications.wxs` 与 `generateAllFileComponents.ps1` 的描述仍提到已移除的运行时，
改为列出实际会安装的库，避免安装器文案误导。

### 2.9 删除无人使用的 Interop DLL

删除上游遗留的 `PowerToys.Interop.vcxproj` 工程及其产物 `PowerToys.Interop.dll`。
该 DLL 的 6 个 WinRT 类在 runner、Peek 模块、预览窗口与单测中均无引用，
PE 导入表也没有任何发布二进制依赖它。

`src/common/interop/` 目录不能整删：`two_way_pipe_message_ipc.*`、`pipe_caller_auth.*`、
`async_message_queue.h`、`shared_constants.h` 与 `pch.h` 被 runner 与 Peek 直接编译或包含，
必须保留。同步移除 `PowerToys.slnx` 的工程条目、`package-release.ps1` 的 `$portable` 项，
并在 MSI 收获脚本中排除旧的 DLL 与 winmd，避免残留构建产物被打包。

---

## 3. 提交清单（可 cherry-pick 的顺序）

```
9893c2d  Trim PowerToys to Peek-only module                     ← 裁剪，只能整体用
54981a4  Convert Peek UI to native C++20 and WTL                ← 1.1
41d9f36  Add native Peek chrome, shell preview hosts, and .NET-free installer  ← 1.1/1.9
f7dea8d  Add minimize and maximize buttons to the native Peek title bar
bdfc96d  Drop Windows App SDK from the runner build
c3363d5  Add Media Foundation playback, native settings, and space-preview fixes ← 1.4
2680ce9  Play media through the system media engine and fix space activation eligibility ← 1.4/1.11
41f6431  Add floating playback controls to the media preview     ← 1.4
b92d4ef  Zoom previews with Ctrl + wheel and show documents with a thumbnail strip ← 1.2/1.3
e860fc3  Hide the title bar behind a floating toolbar, add localization and auto start ← 1.5
222d0cc  Draw the preview without flicker and without a frame around the window ← 1.6
11916bd  feat: size the preview window after its content          ← 1.7 ★
7e25b23  feat: rename the program to Peek2 and use the new icon ← 2.1
b5c98b5  ci: publish the release files when a tag is pushed      ← 2.6
21280d2  chore: remove the parts of the repository the project does not use ← 2.5
2edeec1  refactor: rename the installer to Peek2                 ← 2.1
9950e9c  fix: build the installer without warnings               ← 1.10
e09353e  feat: point the program at the repository of Peek2      ← 2.1
199924c  docs: compare the project with the upstream PowerToys  ← 2.6
72864c6  docs: keep the history of the project free of the upstream ← 2.6
5e97990  refactor: keep the registry of the program out of the one of the upstream ← 2.2/2.3
43acf92  docs: add a landing page for the project               ← 2.6
b673309  docs: explain what to do when the base commit cannot be fetched ← 2.6
781ff44  docs: describe the changes against the upstream        ← 2.6
9cad270  fix: build the projects that the repository holds      ← 2.7
10107a7  chore: remove the support for the group policy         ← 2.2（已移除）
fcbb092  feat: show markdown and web pages as documents         ← 1.12 ★
2e4604f  feat: make the preview bigger and show the information with the font of the interface ← 1.13
bbc639a  feat: turn the pages of a document with the wheel      ← 1.14
4154068  feat: show the video at once and keep its proportions  ← 1.4
d74220b  fix: use the icon of the program in the installer      ← 2.1
f28686f  chore: mention the libraries that are installed instead of the removed one ← 2.8
7bcb6fa  docs: tell what the preview can show now               ← 2.6
b270a60  fix: address review findings across preview, installer, CI and docs
fd42c10  fix: restore upstream MSI constants used by the updater
364375e  ci: move GitHub Actions to Node 24 compatible releases
f578854  fix: satisfy native code analysis rules in media previewer
6a87c41  chore: remove the unused PowerToys.Interop DLL project     ← 2.9
```

**如果只想拿「窗口尺寸跟随内容」这一条**：取 `11916bd`。它依赖
`54981a4`（`IPreviewer.h`、`PreviewHost.*`、`ImagePreviewer.*` 的接口形状）、
`c3363d5`（`MediaPreviewer.h`）、`b92d4ef`（`PagedPreviewer.*`、`PdfPreviewer.*`）
与 `222d0cc`（`PreviewHost` 的双缓冲改动）。

**如果想要整条原生化链路**：从 `54981a4` 起往后是自洽的，但要一并带上 `9893c2d`
（否则 .NET 与原生的两套 Peek 会同时存在）。

---

## 4. 取用方式

```bash
# 只取某一条
git fetch https://github.com/anpho/Peek2.git
git cherry-pick 11916bd

# 取原生化那一段（按顺序）
git cherry-pick 54981a4 41d9f36 f7dea8d bdfc96d c3363d5 2680ce9 41f6431 \
                   b92d4ef e860fc3 222d0cc 11916bd

# 看某个文件相对上游的完整改动
#   上游的基线提交不在本仓库里，先取回来
git fetch https://github.com/microsoft/PowerToys.git 9ddd86d
git diff FETCH_HEAD 11916bd -- src/modules/peek/Peek.UI.Native/Preview/IPreviewer.h
```

> 上面这些哈希是**本仓库重建后的历史**（见 `doc/upstream-changes.md` 的说明），
> 与原始 fork 的哈希不同，因为重建时去掉了上游那条提交。

---

## 5. 验证情况

- **构建**：Debug 与 Release 的 `Peek.UI.Native`、`runner` 与 Release 安装器均 **0 错误 0 警告**
- **窗口尺寸**（120dpi，工作区 2560×1380）：

  | 文件 | 窗口 | 客户区 | 结果 |
  | --- | --- | --- | --- |
  | `sample.pdf`（Letter 单页） | 1036×1336 | 1020×1320 | = 页面物理尺寸 |
  | `multi.pdf`（3 页） | 1201×1336 | 1185×1320 | 1020 页 + 165 缩略图条 |
  | `wide.png`（800×450） | 816×466 | 800×450 | 原尺寸 |
  | `huge.png`（4000×2600） | 2114×1380 | 2098×1364 | 正好铺满工作区高度 |
  | `video_only.mp4`（640×480） | 656×496 | 640×480 | 原尺寸 |

  全部 `inside the work area: True`；真实屏幕抓取确认白页紧贴窗口边缘，外面只剩系统阴影。

- **回归**：缩放、悬浮工具条、媒体控制条、切换文件时重算尺寸（pdf 1036×1336 ↔ png 1216×416）均未受影响。

---

## 6. 已知差异与注意事项

1. **PDF 页面尺寸的单位**：`Windows.Data.Pdf` 的 `PdfPage.Size` 是 **DIP（1/96 英寸）**，
   不是点。早期按点换算会让页面被放大 4/3、比屏幕还高。本项目按 DIP 换算，
   PDF 在屏幕上保持真实物理尺寸。
2. **Shell 扩展改名为 `Peek2.dll`**：不再沿用上游的 `PowerToys.Peek.dll` 名称，相关加载与安装路径已同步更新。
3. **安装目录已改为 `Peek2`**：安装器使用全新 UpgradeCode，厂商改为 `anpho`，
   产品名为 `Peek2`，与上游的升级路径彻底分离，不再为兼容旧升级路径保留 `PowerToys` 目录名。
4. **ETW 提供程序换了 GUID**：见 2.2，否则会覆盖上游在 `WINEVT\Publishers` 下的注册。
