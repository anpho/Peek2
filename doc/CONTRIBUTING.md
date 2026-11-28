# 贡献指南

感谢你参与改进 Peek2。

## 提交之前

1. 编译通过：Debug 与 Release 都是 0 错误、0 警告

   ```powershell
   .\tools\build\build.ps1 -Platform x64 -Configuration Debug
   .\tools\build\build.ps1 -Platform x64 -Configuration Release
   ```

2. 手动验证受影响的预览类型（图片、文本、PDF、TIFF、视频、音频、其它类型回退）。
3. 新增界面文字时记得加入字符串表（见 [localization.md](localization.md)），
   不要把文案写死在代码里。
4. 不要引入新的第三方依赖；若确有必要，请同时更新 `LICENSE` 与第三方许可文件。

## 代码风格

- 遵循仓库中已有的写法，优先复用 `src/common` 中的工具
- 注释解释“为什么”，不要复述代码
- 面向用户的字符串必须通过 `i18n::Get()` / `i18n::Format()` 获取

## 提交信息

```
<类型>: <简短描述>

<正文：为什么改、怎么验证>
```

类型可用 `feat`、`fix`、`refactor`、`docs`、`build`、`chore`。

## 报告问题

请在仓库的 Issue 中描述，并附上：

- 操作系统版本与本项目版本
- 出问题的文件类型与文件名（脱敏）
- 复现步骤
- 如果是界面问题，请附上截图

预览窗口的日志可以通过环境变量打开：

```powershell
$env:PEEK_TRACE = "1"
```

日志写在 `%TEMP%\Peek.Native.trace.log`。
