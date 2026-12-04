# 架构

本项目由三个可执行组件组成，加上若干公共库。

```
                 ┌────────────────────────┐
   资源管理器    │  Peek2.dll    │  Shell 扩展：注册预览处理器与缩略图
   ───────────► │  (src/modules/peek)    │
                 └────────────────────────┘

                 ┌────────────────────────┐
   托盘图标      │  Peek2.exe             │  模块宿主：热键、托盘图标、启动预览窗口
   ───────────► │  (src/runner)          │
                 └───────────┬────────────┘
                             │ 命名事件 / 命令行
                             ▼
                 ┌────────────────────────┐
                 │  Peek2.UI.exe │  预览窗口：原生 C++20 + WTL
                 │  (Peek.UI.Native)      │
                 └────────────────────────┘
```

## 预览窗口（Peek.UI.Native）

原生 Win32 程序，使用 WTL（`3rd-party/wtl`）作为框架，只依赖 Windows 自带的组件：
WIC（图片）、`Windows.Data.Pdf`（PDF）、Media Foundation 的媒体引擎（音视频）、
Shell 预览处理器（其它类型）。

```
main.cpp                 命令行解析（--settings / --runner-pid / 文件列表）、消息循环
PeekWindow.*             主窗口：无标题栏、转发键盘与滚轮、驱动预览器
FloatingToolbar.*        悬浮工具条：分层窗口，自动隐藏，负责窗口的操作按钮
SettingsWindow.*         设置对话框（同样没有标题栏）
AutoStart.*              开机自启动（HKCU Run）
Localization.*           本地化：按用户语言读取字符串表
KeyboardHook.*           低层键盘钩子：空格、Ctrl+W、Alt+方向键
Preview/                 各类型的预览实现
  PreviewHost.*          预览宿主：统一的缩放、滚动、悬停入口
  IPreviewer.*           预览器接口
  ImagePreviewer.*       WIC 图片
  TextPreviewer.*        纯文本
  PdfPreviewer.*         PDF（Windows.Data.Pdf 渲染为 PNG 后交给 WIC，异步渲染 + 位图缓存）
  TiffPreviewer.*        多帧 TIFF
  PptxPreviewer.*        PowerPoint：转换为临时 PDF 后委托 PdfPreviewer
  PagedPreviewer.*       分页文档的公共实现：缩略图条 + 整页 + 缩放平移 + 旋转
  MediaPreviewer.*       音视频（IMFMediaEngine）
  MediaControlBar.*      媒体播放控制条（分层窗口）
  ShellPreviewHandlerPreviewer.*  调用系统预览处理器
  ShellThumbnailPreviewer.*       缩略图回退
  InfoPreviewer.*        图标 + 文件信息卡片
Settings/                设置文件（自带的极简 JSON 读写）
Shell/                   读取资源管理器选中项与当前文件夹内容
```

### 为什么浮动工具条是独立窗口

视频通过 DirectComposition 渲染，DWM 会把它合成在预览窗口的 GDI 内容之上，
放在预览窗口里的子窗口会被画面盖住。因此工具条与媒体控制条都是**独立的顶层分层窗口**
（`WS_POPUP | WS_EX_LAYERED | WS_EX_NOACTIVATE`），用 `UpdateLayeredWindow`
绘制，可以获得圆角与半透明效果；`WS_EX_NOACTIVATE` 保证点击按钮不会让预览失去焦点。

### 预览器接口

```cpp
struct IPreviewer
{
    virtual bool Load(const FileItem& item) = 0;
    virtual SIZE PreferredSize() const = 0;          // 没有固定尺寸内容时的建议尺寸
    virtual SIZE ContentSize() const;                 // 内容的自然尺寸（设备像素）
    virtual SIZE ChromeSize() const;                 // 附加界面，例如缩略图条
    virtual SIZE FitToArea(SIZE available) const;     // 按比例缩放到可用区域
    virtual void SetDpi(UINT dpi);                    // 文档按物理尺寸显示
    virtual void Paint(HDC dc, const RECT& client) = 0;
    virtual bool Zoom(int steps, POINT cursor) = 0;     // Ctrl + 滚轮
    virtual bool ResetZoom() = 0;                      // Ctrl + 0
    virtual bool Scroll(int steps, POINT cursor) = 0;  // 普通滚轮
    virtual void OnSurfaceClick() = 0;
    virtual void OnPointerHover(bool hovered) = 0;
};
```

`PreviewHost` 负责把这些调用分发给当前生效的预览器，并在切换文件时销毁旧的预览器，
保证 WIC 解码器、媒体会话等资源及时释放。

### 窗口尺寸跟随内容

预览窗口的大小由内容决定，而不是固定值：

- 预览器用 `ContentSize()` 报告内容的自然尺寸（PDF 为页面在当前 DPI 下的物理尺寸，
  图片为像素尺寸，视频为画面尺寸），用 `ChromeSize()` 报告附加界面的尺寸（分页文档
  左侧的缩略图条）。
- `FitToArea()` 把内容**等比**缩放到可用区域（显示器工作区减去窗口边框），宽高使用
  同一个缩放系数，因此内容不会被拉变形；结果正好等于 `chrome + 内容 × 系数`，
  预览器再把内容画满这个区域，于是四周不会出现黑边。
- 内容比屏幕大时按比例缩小到屏幕内；比最小可用尺寸小时按比例放大，保证窗口仍然
  看得清。
- `WM_GETMINMAXINFO` 的最小尺寸会跟随内容，避免窗口被系统撑大后又在内容周围留下
  空边。

## 托盘程序（runner）

沿用上游 PowerToys 的 C++ 程序，负责：

- 托盘图标与右键菜单（设置、**项目主页**、关闭）；
- 加载 `Peek2.dll` 模块并注册热键；
- 收到热键后启动 `Peek2.UI.exe`，两者通过命名事件通信；
- 托盘菜单中的“项目主页”会打开 <https://github.com/anpho/Peek2>。

## Shell 扩展（peek）

注册到系统的预览处理器与缩略图提供程序，用于资源管理器的“预览”窗格与缩略图。
