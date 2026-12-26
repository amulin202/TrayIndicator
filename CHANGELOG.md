# 更新记录

## v1.1.0.0

- **稳定性与钩子架构加固**：`WH_KEYBOARD_LL` 低级键盘钩子改为纯异步派发，避免同步调用 `Shell_NotifyIconW` / `UpdateWindow` 触发超时卡顿；补齐按键禁用配对、超时兜底及 NumLock 固件同步；老板键新增非阻塞跨进程查询、虚拟桌面/挂起 UWP `DWMWA_CLOAKED` 过滤、WebView/子窗口鼠标捕获安全检查、关机注销 `WM_ENDSESSION` 恢复及退出清理；缓存 Core Audio 端点并兼容仅报静音虚拟声卡；抽离独立 GDI+ 生命周期守护；`FnKeyBlocker::Stop` 安全等待队列退出。
- **电量引擎与提醒升级**：BLE GATT 改并行扫描、缓存服务发现与事件驱动等待，新增标准 BAS 1.1 `0x2BED` Battery Level Status 及 SIG `0x010D`/`0x010E` 左右耳描述符解析；新增可选本机/笔记本系统电池；HID 补齐 1-bit Button 充电位并支持外部 `profiles\*.json` 声明式扩展；新增 800ms 插拔防抖与连接后 5 秒二次补采；新增 4 种托盘电量样式（圆环+图标 / 圆环+百分比 / 大号数字 / 电池条）、自动追踪最低电量设备、充满电提醒、`<30 分钟` 续航与 TWS 失衡预警、勿扰时段、通知队列防覆盖、设备右键别名/隐藏及一键复制脱敏诊断报告。
- **视觉、DPI 与交互优化**：内嵌 ComCtl32 v6 + `PerMonitorV2` + `longPathAware` 应用清单，消除标签灰底与弹窗左上角闪屏，支持多屏不同 DPI 实时动态缩放（字体、下拉框、按钮与图标同步重排），弹窗保持右下角定位；浮层升级为 32 位预乘 Alpha 抗锯齿圆角分层绘制并显示音量百分比；替换 `Beep()` 为可调音量柔和 PCM 提示音（可选覆盖 Num / Scroll Lock）；同步新版 Scroll Lock 轮廓图标，独立图标支持绿色/单色/Windows 强调色（WCAG 4.5:1 对比度保底）及 Windows 11 首次自动显示；主托盘悬停显示三键状态，重复启动自动唤起设置窗口；老板键新增联动静音与媒体暂停。
- **无损体积瘦身（减重 ~50%，保持 `/MT` 零依赖不加壳）**：原版锁定键 BMP 与多尺寸 ICO 无损转 PNG 帧并清理未用旧位图，使用轻量自研 `mini_json.h` 与纯 Win32 文件/线程/锁替代 `WinRT JSON` 及 `iostream`/`filesystem`/`thread`/`mutex`，启用 `/O1 /Os /GL /LTCG /OPT:REF /OPT:ICF`（x86 约 594 KB / x64 约 713 KB）。
