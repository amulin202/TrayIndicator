#define NOMINMAX
#include "../src/advanced_ui.h"
#include "../src/battery.h"
#include "../src/config.h"
#include "../src/overlay.h"
#include "../src/tones.h"
#include <winrt/base.h>
#include <cmath>
#include <filesystem>
#include <fstream>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

using namespace indicator;

void ExtendedTests() {
    assert(NormalizeHidBattery(0, 0, 100, 0x85, 0x64) == 0);
    assert(NormalizeHidBattery(100, 0, 100, 0x85, 0x64) == 100);
    assert(NormalizeHidBattery(77, 0, 100, 0x85, 0x65) == 77);
    assert(NormalizeHidBattery(255, 0, 100, 0x85, 0x64) == -1);
    assert(NormalizeHidBattery(128, 0, 255, 6, 0x20) == 50);
    assert(NormalizeHidBattery(101, 0, 100, 6, 0x20) == -1);
    assert(NormalizeHidBattery(20, 0, 0, 6, 0x20) == -1);
    assert(NormalizeHidBattery(20, 0, 100, 0x85, 0x66) == -1);

    // Bluetooth SIG 0x2BED Battery Level Status & Namespace Descriptors
    {
        int pct = -1, chg = -1;
        USHORT id = 0;
        bool hasId = false;
        // Flags=0x03 (identifier + level), PowerState=0x21 (present + charging), Extra=0x00, ID=0x010D (Left), Level=84
        const BYTE pkt1[] = {0x03, 0x21, 0x00, 0x0D, 0x01, 84};
        assert(ParseGattLevelStatus(pkt1, sizeof(pkt1), pct, id, hasId, chg));
        assert(pct == 84 && hasId && id == 0x010D && chg == 1);
        assert(ClassifyGattComponent(L"", 1, id) == L"left");
        assert(ClassifyGattComponent(L"", 1, 0x010E) == L"right");
        assert(ClassifyGattComponent(L"Charging Case") == L"case");
        // Missing battery present bit -> rejected
        const BYTE pktBad[] = {0x02, 0x00, 0x00, 50};
        assert(!ParseGattLevelStatus(pktBad, sizeof(pktBad), pct, id, hasId, chg));
        // Out of range level > 100 -> rejected
        const BYTE pktOob[] = {0x02, 0x01, 0x00, 105};
        assert(!ParseGattLevelStatus(pktOob, sizeof(pktOob), pct, id, hasId, chg));
        std::cout << "PASS: Bluetooth SIG 0x2BED Battery Level Status and 0x010D/0x010E component classification.\n";
    }

    BatteryDevice phone;
    assert(ParseAndroidBattery("SERIAL\nGeneric phone\nlevel: 66\nscale: 100\nstatus: 2\n", phone));
    assert(phone.name == L"Generic phone" && phone.percent == 66 && phone.charging && phone.id == L"mobile:serial");
    assert(ParseAndroidBattery("SERIAL\nGeneric phone\nlevel: 100\nscale: 100\nstatus: 5\n", phone) && phone.charging);
    assert(ParseAndroidBattery("SERIAL\n\nmarketname: Pixel Fallback\nlevel: 40\nscale: 80\nstatus: 3\n", phone));
    assert(phone.name == L"Pixel Fallback" && phone.percent == 50 && !phone.charging);
    assert(ParseAndroidBattery("SERIAL\nGeneric phone\nlevel: 255\nscale: 100\n", phone) && phone.percent == -1);
    assert(ParseAndroidBattery("SERIAL\nGeneric phone\nlevel: 10\nscale: 0\n", phone) && phone.percent == -1);
    assert(!ParseAndroidBattery("SERIAL\n", phone));
    assert(!ParseAndroidBattery("VIRTUAL\nVirtual device\nqemu: 1\nlevel: 100\nscale: 100\n", phone));
    assert(!ParseAndroidBattery("VIRTUAL\nVirtual device\nboot_qemu: true\nlevel: 100\nscale: 100\n", phone));
    assert(!ParseAndroidBattery("TV\nNo battery\npresent: false\nlevel: 0\nscale: 100\n", phone));
    BatteryDevice tablet;
    assert(ParseAndroidBattery("TABLET\nTablet\ncharacteristics: tablet\nlevel: 78\nscale: 100\n", tablet) &&
           tablet.kind == BatteryKind::Portable);
    std::cout << "PASS: standard HID validation and Android ADB parsing (including status=5 & marketname fallback).\n";

    // BatteryHistory, sleep-gap protection, persistence & CSV export
    BatteryHistory history;
    BatteryDevice mouse{L"estimate-test", L"Mouse", L"test", 90};
    history.Observe({mouse}, 1000);
    assert(history.SecondsLeft(mouse) < 0);
    for (int i = 1; i <= 3; ++i) { mouse.percent = 90 - i * 2; history.Observe({mouse}, 1000 + i * 600); }
    assert(std::abs(history.SecondsLeft(mouse) - 25200) < 1);
    // Large 2-hour sleep gap must not inflate active discharge duration.
    const double beforeSleep = history.SecondsLeft(mouse);
    history.Observe({mouse}, 1000 + 3 * 600 + 7200);
    assert(std::abs(history.SecondsLeft(mouse) - beforeSleep) < 1);

    wchar_t temp[MAX_PATH]{}, unique[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    GetTempFileNameW(temp, L"tri", 0, unique);
    DeleteFileW(unique);
    assert(CreateDirectoryW(unique, nullptr));
    auto path = std::wstring(unique) + L"\\history.json";
    auto csvPath = std::wstring(unique) + L"\\history.csv";
    history.Save(path, 2800, true);
    BatteryHistory restored;
    restored.Load(path);
    assert(std::abs(restored.SecondsLeft(mouse) - 25200) < 1);
    assert(ExportBatteryHistoryCsv(path, csvPath));
    {
        std::ifstream cf{std::filesystem::path(csvPath)};
        std::string header;
        assert(std::getline(cf, header) && header.find("device_index") != std::string::npos);
    }
    DeleteFileW(path.c_str());
    DeleteFileW(csvPath.c_str());
    RemoveDirectoryW(unique);

    // FullChargeTracker & SmartAlertPolicy
    {
        FullChargeTracker fc;
        BatteryDevice bud{L"bud-1", L"Earbuds", L"BLE", 100};
        // Initial 100% must not fire without observing <100% first.
        assert(fc.Observe({bud}, true).empty());
        bud.percent = 92;
        assert(fc.Observe({bud}, true).empty());
        bud.percent = 100;
        auto ev = fc.Observe({bud}, true);
        assert(ev.size() == 1 && ev[0].part.empty());
        assert(fc.Observe({bud}, true).empty()); // deduplicated

        SmartAlertPolicy smart;
        bud.percent = 40;
        bud.secondsLeft = 20 * 60; // 20 min left
        bud.components = {{L"left", 80, false}, {L"right", 60, false}};
        auto se = smart.Observe({bud}, true);
        assert(se.size() == 2);
        assert(smart.Observe({bud}, true).empty()); // suppressed until hysteresis reset
        bud.secondsLeft = 40 * 60;
        bud.components = {{L"left", 75, false}, {L"right", 70, false}};
        assert(smart.Observe({bud}, true).empty());
        bud.secondsLeft = 15 * 60;
        se = smart.Observe({bud}, true);
        assert(se.size() == 1 && se[0].kind == SmartAlertKind::RuntimeLow);
        std::cout << "PASS: FullChargeTracker, SmartAlertPolicy (runtime & earbud imbalance) and CSV/sleep-gap guards.\n";
    }

    // Tone synthesizer test
    {
        const auto wav = BuildToneWav(880, 80, 50);
        assert(wav.size() > 44 && wav[0] == 'R' && wav[1] == 'I' && wav[2] == 'F' && wav[3] == 'F');
        const auto silent = BuildToneWav(880, 80, 0);
        assert(silent.size() == wav.size());
        std::cout << "PASS: PCM tone WAV synthesis and volume scaling.\n";
    }

    // ActiveIconColor & OverlayMask tests
    {
        assert(ResolveActiveIconColor(L"Green", true) == RGB(0x42, 0xCA, 0x00));
        assert(ResolveActiveIconColor(L"Monochrome", true) == RGB(0xFE, 0xFE, 0xFE));
        assert(ResolveActiveIconColor(L"Monochrome", false) == RGB(0x30, 0x30, 0x30));
        assert(ResolveActiveIconColor(L"#123456", true) == RGB(0x12, 0x34, 0x56));
        for (wchar_t ch : {L'C', L'N', L'S'}) {
            for (bool on : {false, true}) {
                HICON h = KeyIcon(ch, on, true, L"Accent");
                assert(h != nullptr);
                DestroyIcon(h);
            }
        }
        Settings osd;
        osd.osdMode = 2; osd.osdKeys = 7; osd.osdPinned = 2;
        assert(OverlayMask(osd, 0, false) == 2);
        assert(OverlayMask(osd, 4, false) == 6);
        std::cout << "PASS: ActiveIconColor contrast resolution and OverlayMask.\n";
    }

    // Config round-trip & stale BossProcess key purge test
    {
        wchar_t cfgDir[MAX_PATH]{};
        GetTempFileNameW(temp, L"cfg", 0, cfgDir);
        DeleteFileW(cfgDir);
        assert(CreateDirectoryW(cfgDir, nullptr));
        const auto cfgPath = std::wstring(cfgDir) + L"\\config.ini";
        SetEnvironmentVariableW(L"TRAYINDICATOR_CONFIG_PATH", cfgPath.c_str());
        SetEnvironmentVariableW(L"TRAYINDICATOR_DATA_DIR", cfgDir);

        Settings s;
        s.autoStart = false;
        s.soundVolume = 75;
        s.soundAllLocks = true;
        s.activeIconColor = L"Accent";
        s.includeSystemBattery = true;
        s.batteryIconStyle = 2;
        s.batteryAutoLowest = true;
        s.fullChargeAlerts = true;
        s.quietHoursEnabled = true;
        s.quietStartHour = 23;
        s.quietEndHour = 7;
        s.bossMute = true;
        s.bossPauseMedia = true;
        s.bossProcesses = {L"a.exe", L"b.exe", L"c.exe"};
        s.batteryAliases[L"bt:AABBCCDDEEFF"] = L"My Mouse";
        s.hiddenBatteryIds = {L"hid:ignored"};
        assert(SaveSettings(s));
        auto loaded = LoadSettings();
        assert(loaded == s);

        // Shrink bossProcesses and confirm stale BossProcess2 is purged from INI.
        s.bossProcesses = {L"a.exe"};
        assert(SaveSettings(s));
        wchar_t staleBuf[64]{};
        GetPrivateProfileStringW(L"Setting", L"BossProcess2", L"", staleBuf, 64, cfgPath.c_str());
        assert(staleBuf[0] == L'\0');
        assert(LoadSettings() == s);

        SetEnvironmentVariableW(L"TRAYINDICATOR_CONFIG_PATH", nullptr);
        SetEnvironmentVariableW(L"TRAYINDICATOR_DATA_DIR", nullptr);
        DeleteFileW(cfgPath.c_str());
        RemoveDirectoryW(cfgDir);
        std::cout << "PASS: Config round-trip persistence and stale indexed key purge.\n";
    }

    ConnectionPolicy connections;
    mouse.charging = false;
    assert(connections.Observe({}, true, true).empty());
    assert(connections.Observe({mouse}, true, true).empty());
    assert(connections.Observe({}, true, true).empty());
    assert(connections.Observe({mouse}, true, true).empty());
    auto changes = connections.Observe({mouse}, true, true);
    assert(changes.size() == 1 && changes[0].second);
    assert(connections.Observe({}, false, true).empty());
    assert(connections.Observe({}, true, true).empty());
    changes = connections.Observe({}, true, true);
    assert(changes.size() == 1 && !changes[0].second);
    LowBatteryPolicy custom;
    mouse.percent = 35;
    assert(custom.Observe({mouse}, 1000, true, 40).empty());
    assert(custom.Observe({mouse}, 31000, true, 40).size() == 1);
    LowBatteryPolicy criticalOnly;
    mouse.percent = 8;
    assert(criticalOnly.Observe({mouse}, 1000, true, 5).empty());
    assert(criticalOnly.Observe({mouse}, 31000, true, 5).empty());
    mouse.components = {{L"left", 2, true}, {L"right", 80, false}, {L"case", 100, false}};
    LowBatteryPolicy mixed;
    assert(mixed.Observe({mouse}, 1000, true).empty());
    assert(mixed.Observe({mouse}, 31000, true).empty());
}

int wmain(int argc, wchar_t** argv) {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    ExtendedTests();

    LowBatteryPolicy policy;
    BatteryDevice mouse{L"mouse-a", L"Wireless mouse", L"test", 18, false, false, false, BatteryKind::Mouse};
    assert(policy.Observe({mouse}, 1000, true).empty());
    assert(policy.Observe({mouse}, 31000, true).size() == 1);
    assert(policy.Observe({mouse}, 61000, true).empty());
    assert(policy.Observe({}, 91000, true).empty());
    assert(policy.Observe({mouse}, 121000, true).empty());
    mouse.percent = 10;
    assert(policy.Observe({mouse}, 151000, true).empty());
    auto warning = policy.Observe({mouse}, 181000, true);
    assert(warning.size() == 1 && warning[0].stage == 2);
    mouse.percent = 5;
    assert(policy.Observe({mouse}, 211000, true).empty());
    warning = policy.Observe({mouse}, 241000, true);
    assert(warning.size() == 1 && warning[0].stage == 3);
    assert(policy.Observe({mouse}, 271000, true).empty());
    mouse.charging = true;
    assert(policy.Observe({mouse}, 301000, true).empty());
    mouse.percent = 80;
    mouse.charging = false;
    assert(policy.Observe({mouse}, 331000, true).empty());
    mouse.percent = 19;
    assert(policy.Observe({mouse}, 361000, true).empty());
    assert(policy.Observe({mouse}, 391000, true).size() == 1);
    mouse.percent = -1;
    assert(policy.Observe({mouse}, 421000, true).empty());
    mouse.percent = 8;
    assert(policy.Observe({mouse}, 481000, false).empty());

    BatteryDevice second = mouse;
    second.id = L"mouse-b";
    second.percent = 40;
    std::vector<BatteryDevice> duplicates{mouse, second, second};
    second.percent = 75;
    duplicates.push_back(second);
    MergeBatteryDevices(duplicates);
    assert(duplicates.size() == 2);
    BatteryDevice unknown = mouse;
    unknown.percent = -1;
    BatteryDevice exact = mouse;
    exact.percent = 85;
    std::vector<BatteryDevice> readings{unknown, exact};
    MergeBatteryDevices(readings);
    assert(readings.size() == 1 && readings[0].percent == 85);

    {
        BatteryIconRenderer renderer(GetModuleHandleW(nullptr));
        for (int style = 0; style <= 3; ++style) {
            for (int kind = 0; kind < 8; ++kind) {
                mouse.kind = static_cast<BatteryKind>(kind);
                for (int level : {-1, 0, 5, 20, 50, 100}) {
                    mouse.percent = level;
                    const auto icon = renderer.Render(mouse, style, 25);
                    assert(icon);
                    ICONINFO info{};
                    assert(GetIconInfo(icon, &info));
                    BITMAP details{};
                    assert(GetObjectW(info.hbmColor, sizeof(details), &details));
                    if (info.hbmColor) DeleteObject(info.hbmColor);
                    if (info.hbmMask) DeleteObject(info.hbmMask);
                    DestroyIcon(icon);
                }
            }
        }
        mouse.percent = 50;
        mouse.charging = true;
        const auto initial = renderer.Render(mouse, 0, 20);
        assert(initial);
        DestroyIcon(initial);
        const DWORD before = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        for (int i = 0; i < 100; ++i) {
            const auto icon = renderer.Render(mouse, i % 4, 20);
            assert(icon);
            DestroyIcon(icon);
        }
        const DWORD after = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        assert(before == after);
        std::cout << "PASS: all 4 battery icon styles, all device kinds/levels, and 100 cycles with 0 GDI leak.\n";
    }

    if (argc > 1 && std::wstring(argv[1]) == L"--probe") {
        HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        const auto devices = ScanBatteryDevices(stop, true);
        CloseHandle(stop);
        std::cout << "LIVE_DEVICE_COUNT=" << devices.size() << "\n";
        for (const auto& device : devices)
            std::wcout << device.name << L" | " << device.percent << L" | " << device.source << L"\n";
    }
    return 0;
}
