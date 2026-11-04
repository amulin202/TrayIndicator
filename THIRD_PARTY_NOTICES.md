# 参考项目与第三方许可

本文件区分实际使用的素材、功能移植和设计参考。各项目的原始作者、版权声明与许可保持不变；应用程序的公司字段“流氓工作室”不替代这些声明。

| 项目 | 当前使用范围 | 上游许可与随附文件 |
| --- | --- | --- |
| [HaloBattery](https://github.com/HeyOkay/HaloBattery) | 直接使用明暗主题设备电量图标；参考通用蓝牙电量采集与提醒设计 | MIT；原文见 [LICENSE](assets/halobattery/LICENSE.txt)，已内嵌 EXE |
| [CaplockNumlock](https://github.com/itsnateai/CaplockNumlock) | 直接使用多尺寸锁定键 ICO；参考状态轮询与会话恢复同步 | MIT；原文见 [LICENSE](assets/caplocknumlock/LICENSE.txt)，已内嵌 EXE |
| [JXT-Lock-Indicator](https://github.com/jxtsidhu/JXT-Lock-Indicator) | 参考并移植浮层布局、显示模式、主题、缩放、透明度、显示器与拖动固定交互 | MIT；原文见 [LICENSE](licenses/JXT-Lock-Indicator/LICENSE.txt)，已内嵌 EXE |
| [KeySentry](https://github.com/dojosoft/KeySentry) | 移植按键禁用、自定义捕获、老板键及窗口恢复、物理静音状态提示的功能设计，并适配本项目 Win32 实现 | MIT；原文见 [LICENSE](assets/keysentry/LICENSE.txt)，已内嵌 EXE |
| [Battery-Indicator-for-Windows](https://github.com/ParvShah2001/Battery-Indicator-for-Windows) | 参考设备面板、全局快捷键和低电量阈值设计；未引入其厂商协议与设备 profiles | 上游 README 声明 MIT，但核对的本地源码及 GitHub 仓库均缺少其链接的 LICENSE 文件；见 [核查说明](licenses/Battery-Indicator-for-Windows/NOTICE.txt) |

本项目从 KeyboardIndicator 还原原有行为，并保留部分原始位图、程序图标与资源中的原版权信息。当前未取得 KeyboardIndicator 的独立许可证文本，因此不以其他参考项目的 MIT 许可覆盖这些原始资源，也不为整个重建工程另行宣称 MIT 许可。

BT-Charge-Indicator、ModelStatusMonitor 曾用于分析和比较，目前没有保留其代码或素材，不列为已移植项目。
