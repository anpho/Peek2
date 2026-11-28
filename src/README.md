# 源代码

## 目录结构

```
src/
  modules/peek/
    Peek.UI.Native/   预览窗口：原生 C++20 + WTL 程序
    peek/             Shell 扩展：预览处理器与缩略图提供程序
  runner/             托盘图标、模块宿主与热键
  common/             公共库：日志、IPC、主题、版本、DPI 等
```

各部分的职责见 [../doc/architecture.md](../doc/architecture.md)。

## 约定

- 界面部分只使用原生 Win32 与 WTL，不引入 .NET、WinAppSDK 或 WinUI。
- 面向用户的文字一律通过 `i18n::Get()` / `i18n::Format()` 获取。
- 公共功能优先放进 `src/common`，供 runner 与模块共用。
