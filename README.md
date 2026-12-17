# ApkInfo

64 位 C++/Win32 的单 APK 信息卡片工具，复刻 APK Messenger 的界面与交互：无边框自绘卡片展示启动图标、应用名、包名、版本、MD5、支持语言、ABI、权限等信息；附带 `ApkThumb.dll` Explorer 图标/缩略图 Shell 扩展。

## 特性

- **APK 解析**：纯 Windows SDK 实现、不依赖第三方库，直接解析 ZIP、二进制 `AndroidManifest.xml`（AXML）与 `resources.arsc`
- **启动图标提取**：多密度 mipmap、WebP、自适应 XML 图标合成；`ApkThumb.dll` 让资源管理器按 APK 内容显示各自的图标与缩略图
- **单卡片自绘 UI**：卡片、弹出菜单与对话框（选项、关于、更多信息、签名信息、详细权限、文件时间/MD5）
- **文件关联**：仅写 `HKCU\Software\Classes`，无需管理员权限
- **高 DPI**：Per-Monitor V2 感知
- **其他**：APK 签名信息、文件 MD5 计算与进度、ABI 列表、加固特征检测

## 构建

环境：Visual Studio 2022+（PlatformToolset `v145`，Windows 10 SDK），x64。

```bat
:: 方式一：在 Developer Command Prompt 中
build.bat

:: 方式二：直接调用 MSBuild
msbuild ApkInfo.sln /p:Configuration=Release /p:Platform=x64 /m

:: 方式三：CMake
cmake -B build -A x64
cmake --build build --config Release
```

产物：`bin\ApkInfo.exe`（主程序）与 `bin\ApkThumb.dll`（Explorer Shell 扩展）。

## 使用

- 运行 `bin\ApkInfo.exe [apk路径]`，或把 APK 拖到窗口上。
- 配置读取自 `bin\data\set.ini`。
- 文件关联：菜单「选项 → 勾选文件关联 → 保存」，或执行 `register.bat` 注册 Shell 扩展（`regsvr32`）。

## 目录结构

| 路径 | 说明 |
|---|---|
| `ApkCore.h` / `ApkCore.cpp` | 核心库：ZIP/Inflate、AXML 与 ARSC 解析、WIC 解码、自适应图标合成、签名解析、MD5 |
| `ApkInfo.cpp` | 主程序：单卡片自绘 UI、弹出菜单与对话框、配置读写、文件关联注册 |
| `ApkThumb.cpp` / `ApkThumb.def` | COM Shell 扩展（`IExtractIconW`、`IThumbnailProvider` 等） |
| `resource.h` / `ApkInfo.rc` / `app.manifest` | 资源 ID、内嵌数据、清单资源 |
| `assets/`、`data/` | 界面位图素材、权限库、加固特征库与默认配置 |

## 说明

- 本项目为对 APK Messenger（作者 applek）界面的 64 位 C++/Win32 重实现，仅供学习交流。
- 仅使用 Windows SDK，CRT 静态链接（`/MT`）。

## 许可证

[MIT](LICENSE)
