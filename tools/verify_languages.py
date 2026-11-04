"""Real Win32 bilingual UI, tray-menu, persistence and layout checks."""
import argparse
from contextlib import ExitStack
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
from pathlib import Path
import tempfile
import time

import win32api
import win32com.client
import win32gui as gui
from win32com.shell import shell,shellcon

from verify import App,ROOT,read_ini,snapshot,screenshot,wait_for,process_windows,control_font_dc
from test_desktop_state import preserve_numlock,preserve_startup

CHINESE,ENGLISH=0x8010,0x8011
user=c.WinDLL('user32',use_last_error=True)
user.GetSubMenu.argtypes=[w.HMENU,c.c_int];user.GetSubMenu.restype=w.HMENU
user.GetMenuState.argtypes=[w.HMENU,w.UINT,w.UINT];user.GetMenuState.restype=w.UINT
user.GetMenuItemID.argtypes=[w.HMENU,c.c_int];user.GetMenuItemID.restype=w.UINT
user.GetMenuStringW.argtypes=[w.HMENU,w.UINT,w.LPWSTR,c.c_int,w.UINT]
user.GetGuiResources.argtypes=[w.HANDLE,w.DWORD];user.GetGuiResources.restype=w.DWORD
user.GetMenuItemRect.argtypes=[w.HWND,w.HMENU,w.UINT,c.POINTER(w.RECT)]
user.GetMenuItemRect.restype=w.BOOL
gdi=c.WinDLL('gdi32',use_last_error=True)
gdi.SelectObject.argtypes=[w.HDC,w.HGDIOBJ];gdi.SelectObject.restype=w.HGDIOBJ
gdi.GetTextExtentPoint32W.argtypes=[w.HDC,w.LPCWSTR,c.c_int,c.POINTER(w.SIZE)]


def menu_text(menu,index):
    text=c.create_unicode_buffer(512)
    user.GetMenuStringW(menu,index,text,512,0x400)
    return text.value


def inspect_menu(app,capture=None):
    gui.PostMessage(app.main,0x8000,1,0x204)
    hwnd=wait_for(lambda:next((h for h in process_windows(app.process.pid) if gui.GetClassName(h)=='#32768'),None))
    try:
        menu=gui.SendMessage(hwnd,0x1e1,0,0)
        count=gui.GetMenuItemCount(menu)
        texts=[menu_text(menu,i) for i in range(count)]
        index=next(i for i,text in enumerate(texts) if text in ('语言','Language'))
        languages=user.GetSubMenu(menu,index)
        assert languages
        items=[dict(text=menu_text(languages,i),id=user.GetMenuItemID(languages,i),
                    checked=bool(user.GetMenuState(languages,i,0x400)&8)) for i in range(2)]
        rectangles=[]
        for i,text in enumerate(texts):
            if not text:continue
            rect=w.RECT()
            assert user.GetMenuItemRect(None,menu,i,c.byref(rect))
            rectangles.append([rect.left,rect.top,rect.right,rect.bottom])
            assert '\t' not in text and text==text.strip()
            assert not (user.GetMenuState(menu,i,0x400)&0x4000)
        assert len({(rect[0],rect[2]) for rect in rectangles})==1,rectangles
        if capture:screenshot(hwnd,capture)
        return dict(texts=texts,languages=items,rectangles=rectangles)
    finally:
        gui.PostMessage(app.main,0x1f,0,0)
        wait_for(lambda:not gui.IsWindowVisible(hwnd))


def assert_fit(dialog):
    failures=[]
    def child(hwnd,_):
        text=gui.GetWindowText(hwnd)
        if not text or not gui.IsWindowVisible(hwnd) or gui.GetClassName(hwnd)!='Button':return
        size=w.SIZE()
        with control_font_dc(hwnd) as dc:
            assert gdi.GetTextExtentPoint32W(dc,text,len(text),c.byref(size))
            width=gui.GetClientRect(hwnd)[2]
            kind=gui.GetWindowLong(hwnd,-16)&15
            allowance=18 if kind in [2,3,5,6,9] else 10
            if size.cx+allowance>width:failures.append(dict(id=gui.GetDlgCtrlID(hwnd),text=text,text_width=size.cx,control_width=width))
    gui.EnumChildWindows(dialog,child,None)
    assert not failures,failures


@preserve_startup
def verify_startup_name(executable):
    with tempfile.TemporaryDirectory(prefix='TrayIndicator-startup-') as temporary:
        folder=Path(temporary)
        app=App(executable,folder)
        startup=Path(shell.SHGetFolderPath(0,shellcon.CSIDL_STARTUP,None,0))
        legacy=startup/'KeyboardIndicator.lnk'
        current=startup/'TrayIndicator.lnk'
        shortcut=win32com.client.Dispatch('WScript.Shell').CreateShortcut(str(legacy))
        shortcut.TargetPath=str(folder/'KeyboardIndicator.exe');shortcut.Save()
        try:
            app.start('[Setting]\nAutoStart=0\nSound=0\nDisplay=0\n')
            options=app.dialog(0x8001)
            app.set_check(options,1023,True);app.dismiss(options,save=True)
            assert current.exists() and not legacy.exists()
            shortcut=win32com.client.Dispatch('WScript.Shell').CreateShortcut(str(current))
            assert Path(shortcut.TargetPath).resolve()==app.executable.resolve()
            assert Path(shortcut.WorkingDirectory).resolve()==folder.resolve()
            assert read_ini(folder/'config.ini')['Setting']['autostart']=='1'
            app.close();app.start()
            options=app.dialog(0x8001)
            assert gui.SendMessage(gui.GetDlgItem(options,1023),0xf0,0,0)==1
            app.set_check(options,1023,False);app.dismiss(options,save=True)
            assert not current.exists() and not legacy.exists()
            assert read_ini(folder/'config.ini')['Setting']['autostart']=='0'
            app.close()
            (folder/'config.ini').unlink()
            shortcut=win32com.client.Dispatch('WScript.Shell').CreateShortcut(str(legacy))
            shortcut.TargetPath=str(folder/'KeyboardIndicator.exe');shortcut.Save()
            app.start()
            assert current.exists() and not legacy.exists()
            shortcut=win32com.client.Dispatch('WScript.Shell').CreateShortcut(str(current))
            assert Path(shortcut.TargetPath).resolve()==app.executable.resolve()
            assert not (folder/'config.ini').exists()
        finally:
            app.close()


@preserve_numlock
@preserve_startup
def run(executable,output):
    output.mkdir(parents=True,exist_ok=True)
    result={'executable_sha256':hashlib.sha256(executable.read_bytes()).hexdigest(),'checks':{}}
    startup=[Path(shell.SHGetFolderPath(0,folder,None,0))/name
             for folder in [shellcon.CSIDL_STARTUP,shellcon.CSIDL_COMMON_STARTUP]
             for name in ('KeyboardIndicator.lnk','TrayIndicator.lnk')]
    original_links={str(path):path.read_bytes() if path.exists() else None for path in startup}
    app=None
    def stop():
        nonlocal app
        if app:app.close();app=None
    def record(name,value=True):
        result['checks'][name]=value
        print('PASS '+name+': '+json.dumps(value,ensure_ascii=True),flush=True)
    try:
        with tempfile.TemporaryDirectory(prefix='KeyboardIndicator-languages-') as temporary,ExitStack() as cleanup:
            cleanup.callback(stop)
            folder=Path(temporary)
            app=App(executable,folder).start()
            config_file=folder/'config.ini'
            assert not config_file.exists()
            options=app.dialog(0x8001);app.dismiss(options)
            assert not config_file.exists()
            options=app.dialog(0x8001);app.dismiss(options,save=True)
            assert not config_file.exists()
            options=app.dialog(0x8001)
            app.set_check(options,1022,False);app.set_check(options,1022,True)
            app.dismiss(options,save=True)
            gui.SendMessage(app.main,0x111,CHINESE,0)
            gui.SendMessage(app.main,0x111,0x8020,0)  # Already no battery selected.
            assert not config_file.exists()
            for path in startup:assert (path.read_bytes() if path.exists() else None)==original_links[str(path)]
            record('defaults_cancel_unchanged_ok_and_noop_commands_create_no_config',True)
            gui.SendMessage(app.main,0x111,ENGLISH,0)
            assert read_ini(config_file)['Setting']['uilanguage']=='en-US'
            record('first_actual_change_creates_config',True)
            before=(config_file.read_bytes(),config_file.stat().st_mtime_ns)
            options=app.dialog(0x8001);app.dismiss(options,save=True)
            gui.SendMessage(app.main,0x111,ENGLISH,0)
            assert (config_file.read_bytes(),config_file.stat().st_mtime_ns)==before
            stop();app=App(executable,folder).start()
            assert (config_file.read_bytes(),config_file.stat().st_mtime_ns)==before
            record('unchanged_existing_config_and_restart_do_not_write',True)
            stop()
            folder=Path(temporary)/'existing';folder.mkdir()
            # Old custom data must not alter the new built-in language.
            app=App(executable,folder).start('[Setting]\nLanguage=1\nAutoStart=1\nSound=0\nDisplay=0\n[Menu]\nOption=OLD CUSTOM OVERRIDE\n0=OLD CUSTOM LOCATION\n[Tips]\n0=OLD CUSTOM TOOLTIP\n',skin=True)
            options=app.dialog(0x8001)
            state=snapshot(options)
            assert state['title']=='设置'
            assert len(state['controls'])==24
            assert 1031 not in {control['id'] for control in state['controls']}
            assert gui.GetWindowText(gui.GetDlgItem(options,1020))=='双击 Ctrl 查看锁定键状态'
            assert gui.GetWindowText(gui.GetDlgItem(options,1026))=='任务栏滚轮调节音量'
            assert gui.GetWindowText(gui.GetDlgItem(options,1032))=='Scroll Lock 切换静音'
            assert len(app.tooltips(options))==21
            assert 'OLD CUSTOM' not in str(app.tooltips(options))
            assert_fit(options)
            screenshot(options,output/'settings-zh-CN.png')
            record('default_simplified_chinese_and_removed_custom_language',{'controls':len(state['controls']),'tooltips':21})
            # Existing dialogs update while preserving unsaved checkbox choices.
            app.set_check(options,1023,False)
            gui.SendMessage(app.main,0x111,ENGLISH,0)
            assert gui.GetWindowText(options)=='Settings'
            assert gui.SendMessage(gui.GetDlgItem(options,1023),0xf0,0,0)==0
            assert gui.GetWindowText(gui.GetDlgItem(options,1026))=='Taskbar wheel adjusts volume'
            assert gui.GetWindowText(gui.GetDlgItem(options,1032))=='Scroll Lock controls system mute'
            assert len(app.tooltips(options))==21
            assert_fit(options)
            screenshot(options,output/'settings-en-US.png')
            app.dismiss(options)
            menu=inspect_menu(app,output/'menu-en-US.png')
            assert menu['languages']==[dict(text='简体中文',id=CHINESE,checked=False),dict(text='English',id=ENGLISH,checked=True)]
            assert 'Settings' in menu['texts'] and 'Exit' in menu['texts']
            assert menu['texts']==['About','Settings','Language','Battery','','Exit']
            record('tray_language_submenu_and_english_live_switch',menu)
            config=read_ini(folder/'config.ini')['Setting']
            assert config['uilanguage']=='en-US' and config['autostart']=='1'
            assert 'language' not in config
            for path in startup:assert (path.read_bytes() if path.exists() else None)==original_links[str(path)]
            record('language_switch_persists_without_saving_other_options_or_startup',True)
            about=app.dialog(0x8007)
            assert gui.GetWindowText(about)=='About TrayIndicator'
            assert gui.GetWindowText(gui.GetDlgItem(about,1040))=='Developer: LmTec'
            assert gui.GetWindowText(gui.GetDlgItem(about,1041))=='Based on: KeyboardIndicator'
            assert gui.GetWindowText(gui.GetDlgItem(about,1))=='OK'
            screenshot(about,output/'about-en-US.png')
            gui.SendMessage(app.main,0x111,CHINESE,0)
            assert gui.GetWindowText(about)=='关于 TrayIndicator'
            assert gui.GetWindowText(gui.GetDlgItem(about,1))=='确定'
            assert gui.GetWindowText(gui.GetDlgItem(about,1040))=='开发：LmTec'
            assert gui.GetWindowText(gui.GetDlgItem(about,1041))=='基于：KeyboardIndicator'
            screenshot(about,output/'about-zh-CN.png')
            gui.PostMessage(about,0x111,1,0);wait_for(lambda:not gui.IsWindow(about))
            record('about_dialog_switches_immediately',True)
            menu=inspect_menu(app,output/'menu-zh-CN.png')
            assert menu['languages'][0]['checked'] and not menu['languages'][1]['checked']
            assert '设置' in menu['texts'] and '退出' in menu['texts']
            assert menu['texts']==['关于','设置','语言','电量','','退出']
            record('chinese_menu_radio_state',menu)
            # Repeated language updates must clean previous tooltip windows.
            options=app.dialog(0x8001)
            before=user.GetGuiResources(app.handle,0) if hasattr(user,'GetGuiResources') else 0
            for _ in range(20):
                gui.SendMessage(app.main,0x111,ENGLISH,0)
                gui.SendMessage(app.main,0x111,CHINESE,0)
            after=user.GetGuiResources(app.handle,0) if hasattr(user,'GetGuiResources') else 0
            assert len(app.tooltips(options))==21
            assert after<=before+2,(before,after)
            app.dismiss(options)
            record('repeat_language_switch_has_bounded_tooltips',{'switches':40,'gdi_before':before,'gdi_after':after})
            stop()
            app=App(executable,folder).start()
            options=app.dialog(0x8001);assert gui.GetWindowText(options)=='设置';app.dismiss(options)
            gui.SendMessage(app.main,0x111,ENGLISH,0)
            stop();app=App(executable,folder).start()
            options=app.dialog(0x8001);assert gui.GetWindowText(options)=='Settings';assert_fit(options);app.dismiss(options)
            record('both_languages_survive_restart',True)
    finally:
        stop()
    verify_startup_name(executable)
    record('changed_setting_persists_and_startup_uses_current_name_with_legacy_cleanup',True)
    result['startup_unchanged']=all((path.read_bytes() if path.exists() else None)==original_links[str(path)] for path in startup)
    assert result['startup_unchanged']
    (output/'results.json').write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf-8')
    print('LANGUAGES VERIFIED: '+str(len(result['checks']))+' checks; both layouts fit.',flush=True)
    return result


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--exe',type=Path,required=True);parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args();run(args.exe.resolve(),args.output.resolve())
