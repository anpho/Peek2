---
description: '面向 AI 助手的贡献指南：Peek2，基于 PowerToys Peek，只保留文件预览功能'
applyTo: '**'
---

# Peek2 — AI 贡献指南

> 本项目基于 Microsoft PowerToys 的 **Peek**，只保留文件预览功能。界面部分已重写为原生
> C++20 / WTL 程序，不依赖 .NET Framework、Windows App SDK 或 WinUI。

## 仓库结构

| 区域 | 位置 | 说明 |
|------|------|------|
| 预览窗口 | `src/modules/peek/Peek.UI.Native/` | 原生 C++20 + WTL 程序 |
| Shell 扩展 | `src/modules/peek/peek/` | 预览处理器与缩略图提供程序 |
| 托盘宿主 | `src/runner/` | 托盘图标、热键、启动预览窗口 |
| 公共库 | `src/common/` | 日志、IPC、主题、版本等 |
| 安装器 | `installer/` | WiX 安装器，只收集原生产物 |
| 构建脚本 | `tools/build/` | `build.ps1` / `build-essentials.cmd` |
| 第三方 | `3rd-party/wtl/` | WTL 10.1 |

文档见 [README.md](../README.md) 与本目录下的其他文档。

## 构建

```powershell
.\tools\build\build.ps1 -Platform x64 -Configuration Debug
.\tools\build\build.ps1 -Platform x64 -Configuration Release
```

- 退出码 0 = 成功，非 0 = 失败。
- 日志在 `artifacts/logs/<项目名>/build.<配置>.<平台>.errors.log`。
- 编译报错 `MSB6001` 时先删除小写的 `http_proxy` / `https_proxy` 环境变量。
- 提交前 Debug 与 Release 都要 0 错误 0 警告。

## 硬性约束

1. **不引入 .NET / WinAppSDK / WinUI**：界面部分一律使用原生 Win32 + WTL。
2. **界面文字必须本地化**：新增文案要加入 `Peek.UI.Native.rc` 的字符串表，
   并在 `Localization.h` 中补上 `StringId`；代码里用 `i18n::Get()` / `i18n::Format()`，
   不允许写死面向用户的字符串。占位符用 `{0}`、`{1}`。
3. **资源文件用数字语言 id**：`LANGUAGE 0x9, 0x1`，符号名（`LANG_ENGLISH`）在
   rc.exe 中不可用；字符串里的引号要写成 `""`。
4. **ATL/WTL 细节**：`CWindowImpl` 派生对象必须活到窗口销毁之后；
   `CWindow` 的成员会遮蔽同名全局函数，需要时加 `::` 前缀。
5. **资源及时释放**：WIC 解码器、媒体会话、文件流在用完后立刻释放，
   切换文件时销毁旧的预览器。
6. **不要新增第三方依赖**；确有必要时同步更新 `LICENSE` 与第三方许可文件。

## 预览器

新增一种文件类型时，实现 `Preview/IPreviewer.h` 并在 `PreviewHost::CreatePreviewer()`
中按优先级挂上：

```
图片 → 音视频 → PDF → TIFF → 文本 → Shell 预览处理器 → 缩略图 → 信息卡片
```

缩放统一走 `Zoom(steps, cursor)`，滚动走 `Scroll(steps, cursor)`；
`Ctrl + 滚轮` 是缩放，普通滚轮是滚动。

## 验证

本机桌面可能处于锁屏状态，无法真实点击。此时用 `PostMessage` 模拟输入，
用 `PrintWindow` 抓窗口内容；分层窗口（浮动工具条、媒体控制条）抓不到，
只能导出自己的 DIB 验证。

## 提交

- 分支：`feature/xxx`、`fix/xxx`。
- 提交信息：`feat: …`、`fix: …`、`docs: …`。
- 可见的 PR 描述由人撰写，AI 生成的内容只能放在 `<details>` 折叠块中。
