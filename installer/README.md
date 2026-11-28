# 安装器

WiX 安装器，只收集本仓库构建出来的原生产物（不含 WinAppSDK 与 WinUI3 组件）。

## 编译

```powershell
.\tools\build\build-installer.ps1 -Platform x64 -Configuration Release
```

产物位于 `installer\PowerToysSetupVNext\`。

## 说明

- `PowerToysSetupVNext/Peek.wxs`：预览程序与图标。
- `PowerToysSetupVNext/Product.wxs`：产品信息与功能分组。
- `PowerToysSetupVNext/generateAllFileComponents.ps1`：从构建输出目录收集文件。
- `PowerToysSetupCustomActionsVNext/`：安装期需要的自定义动作（原生 C++）。

安装器不负责写入开机自启动项，该项由程序自己的设置界面写入当前用户的 `Run` 键。
