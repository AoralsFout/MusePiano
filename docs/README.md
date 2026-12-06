# MusePiano 开发者指南

## 构建和分发

目标平台为 Windows 11 x64，语言标准为 C++20。安装 MSVC、Windows SDK 10.0.22621 或更新版本、CMake 和 Ninja。Windows SDK 须包含 `audioclientactivationparams.h`。在仓库根目录运行：

```powershell
.\tools\build.cmd
```

该脚本定位 Visual Studio、进入 x64 开发环境、构建 Release、运行 CTest，并用 CPack 生成便携 ZIP。CMake 首次配置时调用 `tools/prepare-winui.ps1`，将固定版本的 Windows App SDK 组件和 C++/WinRT 工具缓存到构建目录，并生成投影与 WinRT 激活清单。ZIP 包含 EXE、应用本地的 Windows App SDK 与 Visual C++ 运行时、资源和文档。分发时保留解压目录内的完整文件。在 x64 Native Tools 命令行也可分步运行：

```powershell
cmake -S . -B build-x64 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TRY_COMPILE_CONFIGURATION=Release
cmake --build build-x64
ctest --test-dir build-x64 -V
cpack --config build-x64/CPackConfig.cmake -B dist
```

## 在 GitHub 发布

向 `main` 推送提交或提交拉取请求时，GitHub Actions 会在 Windows x64 上运行同一个构建脚本，执行 CTest 并打包。发布前先更新 `CMakeLists.txt` 和 `src/app.rc` 的版本，提交并推送。为该提交创建匹配的版本标签，例如下列命令中的 `v1.2.0`。

```powershell
git tag -a v1.2.0 -m "MusePiano 1.2.0"
git push origin v1.2.0
```

标签触发后，工作流核对标签、CMake 项目版本和 EXE 产品版本。测试通过后，发布任务从本次构建取回 ZIP，复核 SHA-256，并把便携包与 `SHA256SUMS.txt` 上传到 GitHub Releases。发布使用 GitHub 为工作流提供的令牌。

## 输入和窗口

`src/app.cpp` 注册 Raw Input 键盘设备，窗口通过 `WM_INPUT` 获取扫描码，区分左右修饰键及扩展键。系统以键盘设备为单位投递消息，应用在接收处按当前键位表筛选，仅配置的轨道进入渲染状态。编辑键和录键操作是两个独立入口。隐藏、换方案或输入设备变化会清理瞬态数据。

覆盖层使用 `WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW`。编辑期间取消鼠标穿透，命中测试区分内部与八个边角，鼠标捕获期间直接按起始矩形计算位置和尺寸。位置字段使用以主屏为原点、按系统 DPI 换算的桌面坐标，尺寸独立按目标显示器 DPI 换算。这样跨不同缩放比例的显示器时，桌面坐标保持连续。

## 渲染和采样

`src/render.cpp` 用 Direct2D 在可复用的预乘 BGRA 表面绘制，DirectWrite 负责文字。通过 `UpdateLayeredWindow` 提交透明窗口。每个音符保存按下和释放时间，头尾按绝对时间和流速定位。尾部在按住时停在接缝。渲染器为最外层粒子和波浪预留空间，再计算统一缩放比例。反转共用同一套几何计算，文字保持正立。

UI 线程通过消息和可等待计时器共同驱动。输入立即刷新。持续动画默认上限 60 FPS，可切换到 120 FPS。画面静止后等待下一条消息。帧率选项是调度上限，实际耗时取决于窗口像素面积、DPI、轨道数与特效。

`src/audio.cpp` 在独立 MTA 线程中使用 WASAPI loopback。默认设备使用混音格式。指定程序使用进程树回环，按可执行文件完整路径重新寻找进程，多个独立同路径实例时取枚举到的第一个根进程。最近 2048 个单声道采样应用 Hann 窗和 FFT，随后按实际柱数映射到对数频带。窄频带插值，宽频带取峰值。应用只保留内存中的短采样缓冲。设备变化、进程退出和暂时无法采集时清零并重试。[微软进程回环示例](https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/)

## 配置事务

`src/model.cpp` 的属性表统一描述名称、类型、范围和初始值。单键以稀疏覆盖继承键帽及音符样式。内置方案由代码生成，配置文件记录当前选择、全局编辑键和自定义方案。

`src/settings.cpp` 编辑当前草稿，渲染立即读取它。“保存”先验证完整方案集合，再写同目录临时文件并原子替换。文件替换成功才更新内存中的回退点。关闭设置从回退点重新载入。设置内切换方案可以预览，托盘切换会持久化当前选择。读入时检查格式版本、字段范围、键位重复和编辑键冲突。

设置窗口在 Win32 宿主的客户区通过 XAML Islands 显示 WinUI 3 控件。首次打开 WinUI 界面时初始化 XAML 和调度队列，输入随主线程的消息循环分派。Raw Input 继续接收物理扫描码，并查询 WinUI 焦点以区分文本输入与按键预览。

快速布局浮条和托盘菜单复用同一个 WinUI 调度队列。浮条宿主在覆盖层边缘显示，保持置顶且不获取焦点。托盘图标通过 Windows 通知区域接收点击，右键菜单使用 WinUI `MenuFlyout`，并标记当前方案。

程序只读写 v3。手动迁移 v2 文件时，先备份原件，将文件头改为 `MusePiano 3`。每个自定义方案的数值行原有 61 项，第 32 项（从 1 开始计数）现在表示键帽流光周期。在行末依次追加键帽呼吸、音符流光和音符呼吸三个周期，初始都复制第 32 项的值。其余行、字段和单键覆盖的编号原样保留。可用 `build-x64\piano_checks.exe 配置文件路径` 校验迁移结果。

波纹使用可平铺的预乘透明度位图，随时间移动画刷坐标。头部高光沿音符真实前沿衰减，反转与松键共用相同几何。

## 验证

本机的实际渲染耗时、内存、回环采集数据和验证范围见[验证记录](verification.md)。

- `piano_checks` 覆盖配置往返、替换、损坏配置、主题透明度、样式继承和 FFT 频带采样。
- `desktop_checks` 在隔离的 Windows 桌面中测试输入和渲染，再在当前桌面用独立临时配置启动真实 EXE。测试检查布局浮条的显示与焦点行为，并通过 UI Automation 验证设置预览、保存回退以及托盘菜单的显示、方案切换和退出。
- 桌面体验验收包括物理键长按及连击、窗口边缘和四角拖动、混合 DPI 拔屏、真实扬声器和指定程序的音频隔离，以及目标显卡与游戏窗口合成。自动化检测结果与这些体验检查分别记录。

## 提交约定

提交标题使用 `type(scope)：中文说明`，scope 可省略，例如 `feat(render)：增加按下波浪特效`。源代码注释使用中文。
