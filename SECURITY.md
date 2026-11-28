# 安全

本项目基于 [Microsoft PowerToys](https://github.com/microsoft/PowerToys)，
其安全策略沿用上游项目：<https://aka.ms/security.md/definition>。

## 报告安全问题

**请不要通过公开的 Issue 报告安全漏洞。**

请通过 <https://msrc.microsoft.com/create-report> 上报，
或发送邮件到 <secure@microsoft.com>（可用
[MSRC PGP 密钥](https://aka.ms/security.md/msrc/pgp) 加密）。

请尽量提供：

- 问题类型（例如缓冲区溢出、权限提升等）
- 相关源文件的完整路径
- 受影响的代码位置（分支、提交或链接）
- 复现所需的配置与步骤
- 概念验证代码（如果有）
- 可能造成的影响

## 本项目特有的注意事项

- 预览窗口以当前用户的权限运行，会读取用户有权访问的文件。
- “开机时自动启动”只在 `HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run`
  下写入一个值，不涉及管理员权限，也不影响其它用户。
- 预览处理器是 Shell 扩展，会被资源管理器以当前用户权限加载。
