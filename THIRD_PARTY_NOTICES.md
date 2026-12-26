# 参考项目与第三方许可

本文件区分实际使用的素材、功能移植和设计参考。各项目的原始作者、版权声明与许可保持不变；应用程序的公司字段“流氓工作室”不替代这些声明。

| 项目 | 当前使用范围 | 上游许可与随附文件 |
| --- | --- | --- |
| [HaloBattery](https://github.com/HeyOkay/HaloBattery) | 直接使用明暗主题设备电量图标；参考通用蓝牙电量采集与提醒设计 | MIT；原文见 [LICENSE](assets/halobattery/LICENSE.txt)，已内嵌 EXE |
| [CaplockNumlock](https://github.com/itsnateai/CaplockNumlock) | 直接使用多尺寸锁定键 ICO（含 v2.6.0 更新的 Scroll Lock 轮廓图标）；参考状态同步、可调音量柔和提示音（`Tones.cs`）、激活图标强调色适配与 WCAG 对比度保底（`ActiveIconColor.cs`）及 Windows 11 托盘自动提升（`TrayIconPromoter.cs`） | MIT；原文见 [LICENSE](assets/caplocknumlock/LICENSE.txt)，已内嵌 EXE |
| [JXT-Lock-Indicator](https://github.com/jxtsidhu/JXT-Lock-Indicator) | 参考并移植浮层布局、显示模式、主题、缩放、透明度、显示器与拖动固定交互，以及重复启动唤起设置窗口与托盘状态提示 | MIT；原文见 [LICENSE](licenses/JXT-Lock-Indicator/LICENSE.txt)，已内嵌 EXE |
| [KeySentry](https://github.com/dojosoft/KeySentry) | 移植按键禁用、自定义捕获、NumLock 固件同步、老板键（含跨进程非阻塞检测、子窗口鼠标捕获防护、联动静音/暂停媒体与崩溃恢复）、物理静音状态提示、抗锯齿分层浮层与热键冲突检测设计 | MIT；原文见 [LICENSE](assets/keysentry/LICENSE.txt)，已内嵌 EXE |
| [Battery-Indicator](https://github.com/dax12312/Battery-Indicator) | 参考 C++20/Win32 多种电量托盘图标样式、系统电池接入、HID/蓝牙接口变化防抖与离线蓝牙快速过滤设计 | MIT；原文见 [LICENSE](licenses/Battery-Indicator/LICENSE.txt)，已内嵌 EXE |
| [Windows-Battery-Indicator](https://github.com/nitishpshah/percentage) | 参考大号清晰数字百分比托盘图标样式（100% 自适应字号）与系统剩余续航提示设计 | MIT；原文见 [LICENSE](licenses/Windows-Battery-Indicator/LICENSE.txt)，已内嵌 EXE |
| [BT-Charge-Indicator](https://github.com/L1GHTSHAPER/BT-Charge-Indicator) | 参考标准 BLE GATT `0x2BED` Battery Level Status、SIG `0x010D`/`0x010E` 左右耳描述符解析、充满电提醒、续航/失衡预警、勿扰时段、上次已知读数保留与脱敏诊断报告设计；未复制其 C# 代码或厂商私有协议 | MIT（见上游仓库） |
| [Battery-Indicator-for-Windows](https://github.com/ParvShah2001/Battery-Indicator-for-Windows) | 参考设备面板、全局快捷键、外置声明式 JSON 外设配置思路、设备别名/隐藏与低电量阈值设计；未复制其内置厂商协议或应用图标 | 上游声明 MIT，但未提供可取得的 LICENSE 文件；见[核查说明](licenses/Battery-Indicator-for-Windows/NOTICE.txt) |

本项目从 KeyboardIndicator 还原原有行为，并保留部分原始位图、程序图标与资源中的原版权信息。当前未取得 KeyboardIndicator 的独立许可证文本，因此不以其他参考项目的 MIT 许可覆盖这些原始资源，也不为整个重建工程另行宣称 MIT 许可。
