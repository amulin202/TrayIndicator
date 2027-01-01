# TrayIndicator
由于工作用笔记本没有CapsLK指示灯，家里台式机键盘没有NUM指示灯，网上很多软件都有类似功能，但是喜欢KeyboardIndicator小巧简单及交互显示图标，于是基于KeyboardIndicator进行修复改造，借鉴其他开源项目部分功能。

Windows 托盘工具：显示键盘锁定键与输入法大小写状态、外接与本机设备电量、系统音量与静音，并提供按键禁用和老板键。基于 KeyboardIndicator 的行为还原，以原生 Win32 / C++20 实现，静态链接零外部运行库依赖（不加壳，x86 约 634 KB / x64 约 762 KB），内置简体中文与 English。

## 当前功能

| 功能 | 用法与行为 |
| --- | --- |
| 锁定键提示 | 显示 Caps Lock、Num Lock、Scroll Lock 状态，主托盘悬停显示三键实时状态；支持独立托盘图标（含绿色 / 单色 / Windows 强调色自适配及 Win11 首次自动显示）、隐藏默认锁定键托盘图标、可调音量柔和提示音（可选覆盖 Num / Scroll Lock）、启动时开启 Num Lock、开机自启动（兼容带版本号/重命名 EXE 的快捷方式平滑接管与清理）、双击指定侧 Ctrl 查看状态，以及重复启动自动唤起设置窗口 |
| 输入法与大写（Win11 极简） | 在「设置 → 托盘」提供单选互斥切换：**① 覆盖原生输入法图标**（通过后台 UIA 定位主/副屏原生输入指示器，大写时实时采样任务栏背景无缝覆盖纯单色 1px 细线 `A`，点击穿透、防右键切回且支持全屏避让，搭配「隐藏默认锁定键托盘图标」可实现 0 新增图标）；**② 三态合一图标**（直载 Windows 原装 `ChsIME.exe` 的 `中`/`英` 资源并匹配原生单色细线 `A`，无冻结自动隐藏系统原生输入法图标且不弹出桌面语言栏，退出/关闭/异常重启自动还原） |
| 浮层（OSD） | 32 位预乘 Alpha 抗锯齿圆角分层浮层；支持经典图片、横排或竖排；切换时提示、常驻、只显示已开启状态或全不显示；可调主题、缩放、透明度、时长、显示器、位置及固定按键（显示按键支持全部不勾选；独立托盘图标启用时需至少勾选 1 个锁定键），支持拖动定位（预览拖动不保存） |
| 音量与静音 | 任务栏滚轮调节音量（缓存 Core Audio 端点）；可选 Scroll Lock 联动静音；物理静音键提示读取真实音频端点状态，显示扬声器、声波、静音标记、数值百分比与音量条，兼容仅报静音不报音量的虚拟声卡 |
| 设备电量 | 汇总系统 PnP、并行 BLE GATT（支持 `0x2A19` 与 BAS 1.1 `0x2BED`、SIG `0x010D`/`0x010E` 左右耳描述符）、标准 HID（含 1-bit Button 充电位）、WGI / XInput、WPD、已授权 Android ADB 及可选本机/笔记本系统电池；支持 800ms 插拔防抖与连接后 5 秒二次补采，并支持 `%LOCALAPPDATA%\TrayIndicator\profiles\*.json` 外部声明式外设扩展 |
| 电量展示与提醒 | 4 种托盘图标样式（圆环+图标 / 圆环+百分比 / 大号数字 / 电池条）、支持自动追踪最低电量设备、变色阈值联动低电阈值；设备面板支持实时刷新、暂停、右键别名重命名/隐藏、保留断连“上次已知”读数与一键复制脱敏诊断报告；提供智能低电量、充满电（100%）、剩余续航 `<30 分钟`、TWS 失衡、连接/断开提醒与勿扰时段，通知队列互不覆盖 |
| 按键禁用 | 预置按键多选、自定义捕获、自动去重与勾选；Esc 取消捕获；异步低级键盘钩子防卡顿，禁用 NumLock 时同步键盘固件状态，并处理按下/释放配对与会话恢复复位 |
| Fn 选项 | 独立复选框，使用 Windows `SystemButtonEventController` 系统接口；启用失败时显示状态并支持重试，退出时安全等待队列关闭 |
| 老板键 | 默认快捷键 Ctrl+Alt+H（默认关闭），内置热键冲突与常用快捷键警告；支持隐藏/恢复前台窗口或指定进程/标题规则，过滤虚拟桌面/挂起 UWP 窗口，隐藏前检查 WebView/子窗口鼠标捕获防止全系统点击假死；可选联动静音（恢复时还原原态）与暂停媒体，支持正常退出、关机及异常重启恢复 |

### 电量与 Fn 的实际边界

电量依赖设备及驱动真实上报。程序不会把不支持电量查询的有线设备、虚拟输入设备或无电池 Android 模拟器显示成有效电池。USB 接收器按物理容器合并，未上报子设备电量时明确说明；如需扩展特定 2.4GHz 外设，可在数据目录 `profiles\` 中放置声明式 JSON 规则文件，核心程序不硬编码厂商私有协议。

Android 电量查询需要系统已安装 ADB、设备开启 USB 调试并授权。程序不捆绑 `adb.exe`；发现物理 Android 接口且服务未运行时，会尝试启动 PATH 中已有的 ADB。

剩余使用时间只在取得至少 30 分钟、至少 3% 电量下降的有效放电记录后估算（并自动排除系统休眠长间隔）；充电或数据不足时不显示虚构时长。系统/笔记本电池则优先显示系统估算的剩余使用时间。

Fn 拦截只适用于 Windows 能收到的系统 Fn 事件。由键盘固件内部处理、未上报给 Windows 的 Fn 或 Fn 组合键可能不受影响，勾选该项不代表所有键盘都能禁用 Fn。

## 参考与移植来源

下面列举实际使用素材、功能移植或设计参考的开源项目，均已适配为原生 Win32 / C++20 实现，完整说明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

| 参考项目 | 实际使用或借鉴内容 | 许可证 |
| --- | --- | --- |
| [HaloBattery](https://github.com/HeyOkay/HaloBattery) | 明暗主题设备电量图标；通用蓝牙电量采集与提醒设计 | [MIT 原文](assets/halobattery/LICENSE.txt) |
| [CaplockNumlock](https://github.com/itsnateai/CaplockNumlock) | 多尺寸锁定键 ICO；状态同步、柔和提示音、强调色与 Win11 托盘自动提升 | [MIT 原文](assets/caplocknumlock/LICENSE.txt) |
| [JXT-Lock-Indicator](https://github.com/jxtsidhu/JXT-Lock-Indicator) | 浮层布局、显示模式、主题、缩放、透明度、拖动固定与重复启动唤起设置 | [MIT 原文](licenses/JXT-Lock-Indicator/LICENSE.txt) |
| [KeySentry](https://github.com/dojosoft/KeySentry) | 按键禁用、NumLock 固件同步、老板键防假死与联动静音、抗锯齿分层浮层与热键检测 | [MIT 原文](assets/keysentry/LICENSE.txt) |
| [Battery-Indicator](https://github.com/dax12312/Battery-Indicator) | 多种电量托盘样式、系统电池接入、HID/蓝牙通知防抖与离线蓝牙快速过滤 | [MIT 原文](licenses/Battery-Indicator/LICENSE.txt) |
| [Windows-Battery-Indicator](https://github.com/nitishpshah/percentage) | 大号清晰百分比数字样式与系统剩余续航提示 | [MIT 原文](licenses/Windows-Battery-Indicator/LICENSE.txt) |
| [BT-Charge-Indicator](https://github.com/L1GHTSHAPER/BT-Charge-Indicator) | 标准 BLE GATT `0x2BED`、SIG `0x010D`/`0x010E`、充满/续航/失衡预警、勿扰时段与诊断报告 | MIT（见上游仓库） |
| [Battery-Indicator-for-Windows](https://github.com/ParvShah2001/Battery-Indicator-for-Windows) | 设备面板、全局快捷键、外置声明式 JSON 外设配置思路与设备别名/隐藏 | 上游声明 MIT，见[核查说明](licenses/Battery-Indicator-for-Windows/NOTICE.txt) |

## 配置与数据

支持默认数据目录与便携模式：

- 默认存储于 `%LOCALAPPDATA%\TrayIndicator`（若程序同目录已存在可写的 `config.ini` 且默认目录尚无配置，则优先保持便携读写）：
  - `config.ini`：界面、提示音、托盘、快捷键、按键禁用、设备别名/隐藏与老板键配置。
  - `battery-history.json`：电量历史，用于放电趋势估算。
  - `hidden-windows.txt`：老板键窗口恢复记录。
  - `native-ime-restore.ini`：三态合一模式隐藏系统原生输入法图标时的自动恢复备份（退出或关闭时自动清理）。
  - `profiles\*.json`（可选）：外部 HID Feature Report 外设配置。

## 从源码构建

需要 Windows、Visual Studio 2022 或更新版本的“使用 C++ 的桌面开发”组件与 Windows SDK，无其他外部依赖。

```powershell
# 同时构建 x86 / x64 Release
.\build.ps1 -Platform All

# 只构建 x64
.\build.ps1 -Platform x64
```

输出为 `bin\x86\TrayIndicator.exe` 与 `bin\x64\TrayIndicator.exe`。内嵌 ComCtl32 v6 + `PerMonitorV2` + `longPathAware` 应用清单及全部图标/位图与第三方 MIT 许可文本。

## 自动构建与 Release 发布

[GitHub Actions 工作流](.github/workflows/build.yml) 对 x86 / x64 分别执行 Release 构建。每次推送到 `main` 均自动构建；两种架构全部成功后，自动发布到仓库的 **Releases** 页面（按 EXE 版本资源生成 `v1.3.0.0` 标签，同版本再次推送时覆盖更新原 Release，并自动提取 `CHANGELOG.md` 对应版本说明），提供独立 EXE、包含 README 和许可证的 ZIP 完整包以及 SHA-256 校验文件。
