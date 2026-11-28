# 本地化

界面上的每一句文字都来自资源文件中的字符串表，代码中不出现写死的文案。

## 结构

| 文件 | 作用 |
| --- | --- |
| `src/modules/peek/Peek.UI.Native/Localization.h` | `StringId` 枚举，值 = 字符串表中的 id |
| `src/modules/peek/Peek.UI.Native/Localization.cpp` | 读取字符串、格式化占位符、选择语言 |
| `src/modules/peek/Peek.UI.Native/Peek.UI.Native.rc` | 每个语言一张 `STRINGTABLE` |

字符串表在资源文件中是这样写的（注意语言用数字表示，符号名 `LANG_ENGLISH`
在资源编译器里不可用）：

```
STRINGTABLE
LANGUAGE 0x9, 0x1 // English (United States)
BEGIN
    1  "Peek"
    4  "Always on top"
    14 "Open with {0}"
END
```

## 使用

```cpp
#include "Localization.h"

// 普通文本
const std::wstring& title = i18n::Get(StringId::SettingsTitle);

// 带占位符的文本，占位符是 {0}、{1}
const std::wstring text = i18n::Format(StringId::CounterFormat,
                                       std::to_wstring(index + 1),
                                       std::to_wstring(count));
```

设置对话框中的控件文字在 `SettingsWindow::ApplyTexts()` 里统一写入，
因为对话框模板本身只有一份，文字在运行时替换。

## 新增一种语言

1. 复制一张字符串表，修改 `LANGUAGE` 与译文：

   ```
   LANGUAGE 0x4, 0x2 // Chinese (Simplified, PRC)
   ```

   常用语言 id：

   | 语言 | 主 id | 子 id |
   | --- | --- | --- |
   | 英语（美国） | 0x9 | 0x1 |
   | 英语（英国） | 0x9 | 0x2 |
   | 简体中文 | 0x4 | 0x2 |
   | 繁体中文 | 0x4 | 0x1 |
   | 日语 | 0x11 | 0x1 |
   | 德语 | 0x7 | 0x1 |
   | 法语 | 0xC | 0x1 |
   | 西班牙语 | 0xA | 0x1 |

2. 在 `Localization.cpp` 的 `kLanguages` 中登记：

   ```cpp
   { L"ja-JP", MAKELANGID(LANG_JAPANESE, SUBLANG_JAPANESE), L"日本語" },
   ```

3. 资源文件需要 UTF-8 编码，并在开头写上 `#pragma code_page(65001)`。

## 调试

用环境变量 `PEEK_LANG` 可以强制使用某种语言，不必更改 Windows 的语言设置：

```powershell
$env:PEEK_LANG = "zh-CN"
x64\Debug\WinUI3Apps\PowerToys.Peek.UI.exe --settings
```

找不到对应语言的译文时，程序会回退到英文；再找不到就显示 `?`，
不会出现空白标签。
