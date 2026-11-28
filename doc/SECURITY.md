# 安全

本项目基于 [Microsoft PowerToys](https://github.com/microsoft/PowerToys)，
其安全策略沿用上游项目：<https://aka.ms/security.md/definition>。

## 本项目特有的注意事项

- 预览窗口以当前用户的权限运行，会读取用户有权访问的文件。
- “开机时自动启动”只在 `HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run`
  下写入一个值，不涉及管理员权限，也不影响其它用户。
- 预览处理器是 Shell 扩展，会被资源管理器以当前用户权限加载。
