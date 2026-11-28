# 安全

## 报告漏洞

本项目是独立仓库 <https://github.com/anpho/Peek2>。请优先通过
[GitHub Security Advisories](https://github.com/anpho/Peek2/security/advisories/new)
**私下**报告漏洞；如果无法使用该入口，请在
[Issues](https://github.com/anpho/Peek2/issues) 中反馈，但不要公开贴出可被直接利用的细节。

## 上游来源说明

本项目基于 [Microsoft PowerToys](https://github.com/microsoft/PowerToys)。
上游的安全策略仅供了解来源参考：<https://aka.ms/security.md/definition>。
上游的安全响应渠道只处理 Microsoft PowerToys 本身的问题，不用于本报告渠道。

## 本项目特有的注意事项

- 预览窗口以当前用户的权限运行，会读取用户有权访问的文件。
- “开机时自动启动”只在 `HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run`
  下写入一个值，不涉及管理员权限，也不影响其它用户。
- 预览处理器是 Shell 扩展，会被资源管理器以当前用户权限加载。
