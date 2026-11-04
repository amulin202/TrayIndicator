# TrayIndicator

Windows 托盘工具：显示键盘锁定键状态、外接设备电量与系统音量，并提供按键禁用和老板键。基于 KeyboardIndicator 的行为还原，以原生 Win32 / C++20 实现，内置简体中文与 English。

- 版本：**1.0.0.0**，关于窗口读取 EXE 版本资源。
- 应用程序公司：**流氓工作室**。
- 系统：Windows 10 / 11，提供 x86、x64 两种独立 EXE，静态链接 C/C++ 运行库。
- 项目地址：[amulin202/TrayIndicator](https://github.com/amulin202/TrayIndicator)。

## 开始使用

构建后运行 `bin\x64\TrayIndicator.exe` 或 `bin\x86\TrayIndicator.exe`。程序以单实例驻留系统托盘；双击托盘图标或通过右键菜单打开设置。

设置统一为 **常规、浮层、托盘、电量、按键、老板键** 六个页签，窗口尺寸一致。“应用”保存并立即生效，窗口继续保持打开；“确定”保存后关闭；“取消”放弃上次应用之后尚未保存的修改。

默认提示位置为右下角，已有位置配置会保留。通过托盘菜单的“语言 / Language”切换简体中文与 English，已打开的设置和关于窗口同步更新。

## 当前功能

| 功能 | 用法与行为 |
| --- | --- |
| 锁定键提示 | 显示 Caps Lock、Num Lock、Scroll Lock 状态，支持独立托盘图标、Caps 提示音、启动时开启 Num Lock，以及双击指定侧 Ctrl 查看状态 |
| 浮层 | 经典图片、横排或竖排；切换时提示、常驻或只显示已开启状态；可调主题、缩放、透明度、时长、显示器、位置及固定按键，支持拖动定位 |
| 音量与静音 | 任务栏滚轮调节音量；可选 Scroll Lock 联动静音；物理静音键提示读取当前音频端点状态，以扬声器、声波、静音标记和音量条显示 |
| 设备电量 | 汇总系统 PnP、蓝牙 GATT、标准 HID、WGI / XInput、WPD 及已授权 Android ADB 上报；设备面板可刷新、暂停采集，并可配置打开面板的快捷键 |
| 电量提醒 | 单设备托盘图标、低电量与连接提醒、电量历史和剩余使用时间估算；明暗主题与 DPI 适配 |
| 按键禁用 | 预置按键多选、自定义捕获、自动去重与勾选；Esc 取消捕获；保存后按对应按键拦截，并处理按下与释放配对 |
| Fn 选项 | 独立复选框，无需手动捕获，使用 Windows 系统按键事件接口；启用失败时显示状态并支持重试 |
| 老板键 | 默认快捷键 Ctrl+Alt+H，功能默认关闭；可隐藏或恢复前台窗口，也可从当前用户的可见应用进程列表多选目标，支持刷新、标题规则、退出及异常重启后的恢复 |

### 电量与 Fn 的实际边界

电量依赖设备及驱动真实上报。程序不会把不支持电量查询的有线设备、虚拟输入设备或无电池 Android 模拟器显示成有效电池。USB 接收器按物理容器合并，接收器未上报子设备电量时明确说明；不通过名称猜测并拆成鼠标、键盘。

Android 电量查询需要系统已安装 ADB、设备开启 USB 调试并授权。程序不捆绑 `adb.exe`；发现物理 Android 接口且服务未运行时，会尝试启动 PATH 中已有的 ADB。未实现厂商专用电量协议，设备支持情况取决于其标准接口。

剩余使用时间只在取得至少 30 分钟、至少 3% 电量下降的有效放电记录后估算；充电或数据不足时不显示虚构时长。

Fn 拦截只适用于 Windows 能收到的系统 Fn 事件。由键盘固件内部处理、未上报给 Windows 的 Fn 或 Fn 组合键可能不受影响，勾选该项不代表所有键盘都能禁用 Fn。

## 修复了原版哪些问题

以下为 KeyboardIndicator 原有行为的修复；电量、按键禁用和老板键属于新增扩展功能。

| 原版问题 | 当前处理 |
| --- | --- |
| 皮肤与语言同时启用可能崩溃 | 位图和文本独立管理，失败路径释放已加载资源 |
| 配置读写位置不一致 | 统一配置路径、保存与迁移逻辑，保存失败时反馈错误 |
| 锁定键重复消息令显示状态错误 | 忽略按键自动重复，释放后读取真实状态，并增加轮询和会话恢复同步 |
| GDI 资源泄漏、提示窗重绘空白 | 缓存位图与后备缓冲区，配对释放 GDI 对象，统一重绘路径 |
| 淡出途中再次触发提示亮度不恢复 | 重新进入淡入与停留状态，恢复目标透明度 |
| Ctrl 提示关闭、左右 Ctrl 和组合键判断不正确 | 按开关与所选侧识别两次完整点击，排除组合键 |
| 关闭自启动仍残留快捷方式 | 清理程序自有启动项及原版遗留链接，处理失败时给出提示 |
| 翻译文本截断、界面布局拥挤 | 内置中英文，按文字测量控件与布局；设置统一页签，关于窗口按内容收紧 |
| 音频接口失败导致异常 | 检查 COM 初始化、默认端点、接口激活和读写结果 |
| Explorer 重建后托盘图标消失 | 响应 TaskbarCreated，重新读取状态并注册图标 |
| 现代任务栏滚轮调节音量失效 | 识别主、副任务栏窗口，累计滚轮增量并由主线程操作音频 |

此前验证中，托盘恢复通过 TaskbarCreated 消息复现，未直接重启 Explorer；任务栏滚轮已在本机主任务栏验证，未作实体多显示器验证。

## 参考与移植来源

下面仅列当前实际使用素材或保留了功能移植的项目。C# / Python 参考中的设计已适配为本项目的原生 Win32 实现。

| 参考项目 | 实际使用或移植内容 | 许可证 |
| --- | --- | --- |
| [HaloBattery](https://github.com/HeyOkay/HaloBattery) | 直接使用明暗主题电量设备图标；参考蓝牙电量采集与提醒设计 | [MIT 原文](assets/halobattery/LICENSE.txt) |
| [CaplockNumlock](https://github.com/itsnateai/CaplockNumlock) | 直接使用多尺寸锁定键 ICO；参考轮询、会话恢复与状态同步 | [MIT 原文](assets/caplocknumlock/LICENSE.txt) |
| [JXT-Lock-Indicator](https://github.com/jxtsidhu/JXT-Lock-Indicator) | 浮层布局、显示模式、主题、缩放、透明度、显示器选择、拖动与固定 | [MIT 原文](licenses/JXT-Lock-Indicator/LICENSE.txt) |
| [KeySentry](https://github.com/dojosoft/KeySentry) | 按键禁用、自定义捕获、老板键及窗口恢复、物理静音状态提示 | [MIT 原文](assets/keysentry/LICENSE.txt) |
| [Battery-Indicator-for-Windows](https://github.com/ParvShah2001/Battery-Indicator-for-Windows) | 设备面板、全局快捷键和低电量阈值交互设计 | 上游声明 MIT，但未提供可取得的 LICENSE 文件；见[核查说明](licenses/Battery-Indicator-for-Windows/NOTICE.txt) |

完整说明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。公司字段不改变原版资源与第三方项目的版权归属。BT-Charge-Indicator、ModelStatusMonitor 仅参与过分析，没有作为当前移植成果列入。

## 配置与数据

默认存储于 `%LOCALAPPDATA%\TrayIndicator`：

- `config.ini`：界面、快捷键、按键禁用和设备提醒配置。
- `battery-history.json`：电量历史，用于放电趋势估算。
- `hidden-windows.txt`：老板键窗口恢复记录。

仓库 [examples](examples/) 中提供配置示例。验证工具使用 `TRAYINDICATOR_CONFIG_PATH` 与 `TRAYINDICATOR_DATA_DIR` 隔离测试配置和数据，避免覆盖日常设置。

## 从源码构建

需要 Windows、Visual Studio 2022 或更新版本的“使用 C++ 的桌面开发”组件、Windows SDK 与 Python 3。普通构建只依赖 Python 标准库，无需安装验证工具的第三方包。

在项目根目录执行：

```powershell
# 同时构建 x86 / x64 Release
.\build.ps1 -Platform All

# 只构建 x64
.\build.ps1 -Platform x64

# 构建并运行电量模块的原生测试
.\build.ps1 -Platform All -BatteryTests
```

输出为 `bin\x86\TrayIndicator.exe` 与 `bin\x64\TrayIndicator.exe`。脚本通过 VSWhere 定位 MSVC，以 C++20 和静态运行库构建，检查 PE 架构与系统版本；程序所需位图、图标及已取得的参考项目许可证内嵌在 EXE 中。

桌面交互验证脚本位于 `tools/verify_*.py`，需要交互式 Windows 桌面及对应 Python 依赖；涉及按键、音量、窗口隐藏的检查应在可控桌面执行。历史分析与本机测试产物不加入源码仓库。

## 自动构建

[GitHub Actions 工作流](.github/workflows/build.yml) 对 x86 / x64 分别执行 Release 构建和电量模块测试，并上传程序、README 和第三方许可文件。支持推送到 `main`、Pull Request 以及 Actions 页面手动运行；仅修改 Markdown 文档时跳过自动构建。

本地提交不会触发 GitHub Actions。工作流需在后续推送至 GitHub 后生效；自动构建不执行桌面交互测试，也不自动发布 Release。
