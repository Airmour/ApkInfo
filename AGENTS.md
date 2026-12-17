# AGENTS.md — ApkInfo

本文件供 AI Agent / 后续维护者快速理解并安全修改本工程。

## 项目概述

- **目标**：64 位 C++/Win32 复刻 `APK Messenger`（作者 applek，v4.3.0.0，关于页写 4.1）：无边框固定尺寸的自绘单 APK 信息卡片（图标、包名、版本、MD5、标签、缩略图、权限等）+ 自绘弹出菜单/对话框（选项、关于、更多信息、签名信息、详细权限、时间/文件 MD5 提示），读取 `data\set.ini`，并保留 `ApkThumb.dll` 修复原程序 Explorer 图标预览缺陷（原程序只写静态 `DefaultIcon = exe,0`）。
- **平台**：Windows x64（VS2022+，PlatformToolset `v145`，Windows 10 SDK）。
- **依赖**：仅 Windows SDK（`comctl32`、`shell32`、`ole32`、`windowscodecs`、`bcrypt`、`crypt32`），**不引入第三方库**；CRT 静态链接（`/MT`）。
- **产物**：`bin\ApkInfo.exe`（主程序）与 `bin\ApkThumb.dll`（Explorer Shell 扩展）。

## 仓库结构

| 路径 | 说明 |
|---|---|
| `ApkCore.h` / `ApkCore.cpp` | 核心库：ZIP 读取、自实现 raw-DEFLATE、二进制 AXML 解析、`resources.arsc` 资源解析（含 sparse/off16/off32/compact entry）、WIC 解码、自适应图标合成、内存缓存、签名解析、MD5/解压、DPI 工具函数 |
| `ApkInfo.cpp` | 主程序：复刻原程序的单卡片自绘 UI（无边框主卡片、弹出菜单、选项/关于/更多信息/签名/权限/提示对话框）、`data\set.ini` 读写、文件关联注册（HKCU） |
| `ApkThumb.cpp` / `ApkThumb.def` | COM Shell 扩展：`IExtractIconW` + `IPersistFile` + `IInitializeWithFile` + `IThumbnailProvider` |
| `resource.h` / `ApkInfo.rc` / `app.manifest` | 资源 ID、内嵌 permission.dat/soinfo.dat、清单资源（comctl32 v6 + PerMonitorV2 DPI） |
| `assets/*` | 原程序复刻用的位图图标（floppy/box/magnifier/clock/doc/pencil/star/plus 等）与 app.ico |
| `data/*` | 运行时数据：`permission.dat`（权限库）、`soinfo.dat`（加固特征库）、`set.ini`（配置，运行时也拷贝/读取 `bin\data\`） |
| `ApkInfo.sln` / `ApkInfo.vcxproj` / `ApkThumb.vcxproj` | VS2022 工程 |
| `CMakeLists.txt` | 备选构建入口 |
| `build.bat` / `register.bat` | 构建 / 注册脚本 |

## 构建与运行

```bat
:: 本机可用 VS 18 Enterprise MSBuild
"D:\Program Files\Microsoft Visual Studio\18\Enterprise\MSBuild\Current\Bin\MSBuild.exe" ApkInfo.sln -p:Configuration=Release -p:Platform=x64 -m -v:minimal
:: 或在「Developer Command Prompt for VS 2022」中执行
build.bat
```

CMake 备选：

```bat
cmake -B build -A x64
cmake --build build --config Release
```

- 主程序直接运行 `bin\ApkInfo.exe [apk路径]`；也可把 APK 拖到窗口上。
- 配置读取自 `bin\data\set.ini`（`[settings]`：`jdkDir`、`lang`、`defaultName`、`relation`、`OpenAPK`，GBK 编码）。
- 关联注册：程序菜单「选项 → 勾选文件关联 → 保存」，或执行 `register.bat`（内部调用 `regsvr32`）。
- **注册表只写 `HKCU\Software\Classes`，不需要管理员权限**：
  - ProgID：`ApkInfo.File`
  - CLSID：`{7A9E1F62-3C4B-4D8A-9E11-5F2C8B0A6D34}`
  - `ShellEx\IconHandler` 与 `ShellEx\{e357fccd-a995-4576-b01f-234630154e96}`（缩略图处理器）
  - `open\command` 已对 exe 路径加引号（原程序未加引号，是相关缺陷）
- 取消注册：选项里取消勾选并保存，或 `regsvr32 /u bin\ApkThumb.dll`。
- 修改关联或扩展后若 Explorer 未刷新：重启 `explorer.exe` 或重新登录；必要时 `ie4uinit.exe -show`。

## 数据流与关键设计

**启动图标提取**（`ApkCore.cpp` → `ExtractLauncherIcon`）：

1. 打开 APK 为 ZIP，定位 `AndroidManifest.xml`（二进制 AXML）。
2. `WalkXml` + `ParseManifest` 取 `package`、`versionName/Code`、`minSdk/targetSdk`、`label`、`application/@android:icon` 资源 ID 与 `uses-permission`。
3. `ResTable` 解析 `resources.arsc`，把资源 ID 映射到密度最高的字符串路径（如 `res/mipmap-xxxhdpi/ic_launcher.png`）。
4. 从 ZIP 解压条目（自实现 inflate，`InflateRaw`，上限 512MB 防滥用）。
5. 用 WIC（`IWICImagingFactory`）解码并缩放到目标尺寸，统一为 32bpp **预乘 alpha** 的 BGRA（`RasterImage`）。
6. 若路径是 `.xml`（自适应图标）：`DecodeAdaptive` 解析 `background`/`foreground` drawable，颜色或位图合成，再做圆角遮罩。
7. 结果按 `路径 | 文件大小 | 修改时间 | 请求尺寸` 缓存在进程内（`g_cache`，`std::mutex` 保护）。
8. 资源解析失败时 `FindFallbackIcon` 按 `ic_launcher` / `app_icon` / `icon` 与密度名扫描 ZIP 兜底。

**主界面与对话框复刻（ApkInfo.cpp）**：

- 主窗口为固定逻辑尺寸 479x197 的无边框卡片（自绘标题栏、关闭 X、图标按钮行、语言下拉、信息区、权限条、手机预览位图），按当前 DPI 用 `DS()/S()` 缩放绘制。
- 全部弹窗（`ApkInfoDlg`，`DlgDraw` 统一绘制）：提示/时间/MD5、选项、关于、更多信息、签名信息、详细权限；弹出菜单 `ApkInfoMenu`、下拉列表 `ApkInfoCombo` 亦为自绘。
- 标题栏关闭 X：10x10 逻辑像素，常态 `RGB(116,116,116)`、悬停 `RGB(249,120,102)`，线宽 2。
- 关于页图标：蓝色 `RGB(43,133,233)` 缺口圆环（GDI 几何画笔圆头 `Arc`，中心 (48.5,65.5)、半径 21.5、线宽 5，缺口在右下）+ 感叹号。
- 「更多信息」文本布局与原程序 aapt/VBScript.RegExp 行为对齐：各行冒号后无空格（`支持平台：` 后有一个空格）；支持语言来自 `ApkInfo::aaptLocales`（按 `resources.arsc` type chunk 顺序去重、默认 `--_--`、原始 locale 字节直出，非 ASCII → U+FFFD，含控制字符的损坏 token 在拼接后转为 `\r\n`，从而复现原程序第 6 行以引号开头的换行）；绘制用宽矩形不折行并裁剪到内框 x8..402。
- 「签名信息」只显示固定标签行 `所有者：发布者：证书MD5：证书SHA1：证书SHA256：序列号：有效期：`（原程序如此）。
- 选项对话框：勾选文件关联（13x13 蓝框蓝勾）、JDK 路径/默认语言/自定义保存名编辑框，保存写回 `bin\data\set.ini`；按钮 `。。。` 对应原程序。

**高 DPI**：

- `EnableDpiAwarenessPerMonitorV2()` 动态加载 `SetProcessDpiAwarenessContext`，失败回退 `SetProcessDpiAwareness`；`app.manifest` 同时声明 `PerMonitorV2`。
- `WM_DPICHANGED` 重建字体 `CreateFonts(dpi)` 与布局并按系统建议矩形 `SetWindowPos`。
- 所有尺寸用 `DS(dpi,p)` / `ScaleDpi`（`MulDiv`）；每次按当前窗口 DPI 计算。

**Shell 扩展**：

- 单个 COM 类 `CApkThumb` 同时实现 4 个接口，`QueryInterface` 显式 `static_cast` 解决多重 `IUnknown` 歧义。
- `GetIconLocation` 返回 `GIL_NOTFILENAME | GIL_DONTCACHE`，强制 Explorer 调 `Extract` 并按文件取图标（不能用缓存，否则仍会统一图标）。
- `IThumbnailProvider::GetThumbnail` 返回 `HBITMAP` + `WTSAT_ARGB`。
- 导出符号在 `ApkThumb.def`；`DllRegisterServer` 写 HKCU 注册表并 `SHChangeNotify`。

## 代码约定 / 易错点

- 源码 UTF-8；Win32 调用统一用宽字符 API；字符串转换仅用 `Utf8ToWide` / `WideToMultiByte`。
- 不要把 `HKEY_LOCAL_MACHINE` 写入逻辑加进来；保持 per-user 注册。
- `InflateRaw` 是公共领域 "puff" 思路的手写实现，改动后务必回归测试；注意 `push_back` 复用引用需先拷贝值（当前已处理）。
- `ResTable` 支持 sparse（flags 0x01）、16 位偏移（0x02）、32 位偏移与 compact entry（flags 0x0008）；资源解析失败时保留 ZIP 扫描兜底 `FindFallbackIcon`。
- `ResTable::locales_` 用于语言下拉（跳过 3 字节 packed 语言配置，默认记 `--`）；`ResTable::aaptLocales_`（`ApkInfo::aaptLocales`）仅用于「更多信息」，包含原始/损坏 token，**不要把两者混用**。`native-code` 的 ABI 列表需按字母序排序以匹配 aapt 输出。
- `ResTable` 的 density 读取在 `ResTable_type` chunk 偏移 34（header 20 + config 14），依赖 `headerSize >= 36`；不要随意改偏移。
- `CreateBitmapFromImage` 生成 top-down 32bpp DIB（`biHeight` 负数）；预览与图标绘制用预乘 alpha。对话框文本用 GDI `DrawTextW`（宽字符、`DT_NOPREFIX`），不要加 `DT_WORDBREAK` 到「更多信息/签名信息」。
- 构建用本机 MSBuild 实际编译验证；若换到无编译工具的环境，不要声称已编译成功。

## 验证清单（真实 APK 样本）

1. 准备多个 APK（不同图标、不同 locale 噪声、不同 ABI），命令行或拖放打开。
2. 逐项检查主卡片与弹出菜单；打开选项/关于/更多信息/签名信息/详细权限/时间/MD5 与原始程序截图对照（可 200% DPI 截图后 2x2 平均到逻辑像素比较）。
3. 「更多信息」：确认支持语言按 aapt 顺序、以 `'--_--'` 开头、损坏 token 产生换行且下一行以引号开头；无损坏 token 的 APK 不应多出一行；支持平台按 `'armeabi' 'armeabi-v7a' 'x86'` 排序。
4. 选项里切换文件关联并保存后，`bin\data\set.ini` 保持 `[settings]` 格式；注册关联后 Explorer 大图标/详细信息显示各自图标，且加载 `ApkThumb.dll`。
5. 覆盖样本：普通 PNG 图标、多密度 mipmap、自适应 XML 图标、WebP、损坏 ZIP、无图标 APK、中文文件名/长路径。
6. 切换显示器 DPI（如 100% ↔ 150% ↔ 200%）检查字体、图标、布局是否正确缩放。

## 已知限制

- 原程序为 32 位 E 语言/ExDUI 程序，通过调用自带 `aapt.exe d badging` 获取元数据；本复刻直接解析 AXML/ARSC，故个别字段为近似（如屏幕大小取自 manifest 标志、ABI 来自 ZIP `lib/` 目录并排序）。
- 原程序用 GDI+ 在 96 DPI 下渲染；复刻用 GDI 按当前 DPI 缩放，文本/字体在像素级会有抗锯齿与字重差异，几何布局一致。
- WebP 解码依赖系统已安装的 WIC 编解码器。
- 自适应图标按「背景 + 0.66 前景 + 圆角矩形遮罩」近似，非各厂商启动器形状。
- 批量改名/另存/删除等原程序辅助工具界面未复刻；「签名信息」按原程序实际表现只显示固定标签行。
- 标签若为资源引用且资源表解析失败，会显示 `(no label)`。
