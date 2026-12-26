"""Exercise native advanced settings, OSD, recovery, hotkeys and the live device panel."""
import argparse
import ctypes as c
from ctypes import wintypes as w
from pathlib import Path
import struct
import tempfile
import time
from contextlib import ExitStack
import frida
import win32api
import win32con
import win32gui as gui
from PIL import ImageGrab
from verify import App,wait_for,process_windows,read_ini,screenshot,lock_state,toggle,kernel,control_font_dc
from verify_languages import assert_fit
from test_desktop_state import preserve_startup,preserve_numlock


HOOK=r'''
let calls=0;
const off=Process.pointerSize===8?{id:16,flags:20,tip:40}:{id:8,flags:12,tip:24};
Interceptor.attach(Process.getModuleByName('setupapi.dll').getExportByName('SetupDiGetClassDevsW'),{onEnter(){calls++;}});
Interceptor.attach(Process.getModuleByName('shell32.dll').getExportByName('Shell_NotifyIconW'),{
 onEnter(args){const p=args[1];send({op:args[0].toUInt32(),id:p.add(off.id).readU32(),flags:p.add(off.flags).readU32(),tip:p.add(off.tip).readUtf16String()});}
});
let failHook=false;
const unhook=new NativeFunction(Process.getModuleByName('user32.dll').getExportByName('UnhookWindowsHookEx'),'bool',['pointer']);
Interceptor.attach(Process.getModuleByName('user32.dll').getExportByName('SetWindowsHookExW'),{
 onEnter(args){this.keyboard=args[0].toInt32()===13;},
 onLeave(ret){if(failHook&&this.keyboard&&!ret.isNull()){unhook(ret);ret.replace(0);send({hookFailed:true});}}
});
rpc.exports={count(){return calls;},fail(value){failHook=value;}};
'''


def dialogs(app):
    result=[]
    for hwnd in process_windows(app.process.pid):
        try:
            if gui.GetClassName(hwnd)=='#32770' and gui.IsWindowVisible(hwnd):result.append(hwnd)
        except gui.error:
            pass  # A tooltip or preview may be destroyed after enumeration.
    return result


def has_control(hwnd,control):
    try:return bool(gui.GetDlgItem(hwnd,control))
    except Exception:return False


def open_advanced(app):
    gui.PostMessage(app.main,0x111,0x8001,0)
    advanced=wait_for(lambda:next((h for h in dialogs(app) if has_control(h,1090)),None))
    children=[];gui.EnumChildWindows(advanced,lambda h,_:children.append(h),None)
    basic=next(h for h in children if gui.GetClassName(h)=='#32770' and has_control(h,1026))
    assert has_control(advanced,1090) and gui.SendMessage(gui.GetDlgItem(advanced,1090),0x1304,0,0)==6
    return basic,advanced


def dismiss(hwnd,accept=False):
    gui.PostMessage(hwnd,0x111,1 if accept else 2,0)
    wait_for(lambda:not gui.IsWindow(hwnd))


def page(app,dialog,index):
    tab=gui.GetDlgItem(dialog,1090)
    remote=kernel.VirtualAllocEx(app.handle,None,64,0x3000,0x04)
    assert remote
    try:
        assert gui.SendMessage(tab,0x130a,index,remote)
        left,top,right,bottom=struct.unpack('<4i',app.read(remote,16))
        position=win32api.MAKELONG((left+right)//2,(top+bottom)//2)
        gui.SendMessage(tab,0x201,1,position);gui.SendMessage(tab,0x202,0,position)
        target=[None,1101,1120,1130,1300,1320][index]
        if target is not None:wait_for(lambda:gui.IsWindowVisible(gui.GetDlgItem(dialog,target)))
    finally:
        kernel.VirtualFreeEx(app.handle,c.c_void_p(remote),0,0x8000)


def set_number(hwnd,control,value):
    gui.SendMessage(gui.GetDlgItem(hwnd,control),win32con.WM_SETTEXT,0,str(value))


def control_text(hwnd,control):
    user=c.WinDLL('user32');user.SendMessageW.argtypes=[w.HWND,w.UINT,w.WPARAM,w.LPARAM];user.SendMessageW.restype=w.LPARAM
    value=c.create_unicode_buffer(512)
    user.SendMessageW(gui.GetDlgItem(hwnd,control),win32con.WM_GETTEXT,512,c.addressof(value))
    return value.value


def font_signature(hwnd):
    gdi=c.WinDLL('gdi32');gdi.GetObjectW.argtypes=[w.HGDIOBJ,c.c_int,c.c_void_p]
    font=gui.SendMessage(hwnd,0x31,0,0);data=c.create_string_buffer(92)
    assert gdi.GetObjectW(font,92,c.byref(data))==92
    height=struct.unpack_from('<i',data.raw,0)[0];weight=struct.unpack_from('<i',data.raw,16)[0]
    face=data.raw[28:92].decode('utf-16le').split('\0',1)[0]
    return face,height,weight


def combo_height(dialog,control):
    hwnd=gui.GetDlgItem(dialog,control);gdi=c.WinDLL('gdi32')
    gdi.GetTextMetricsW.argtypes=[w.HDC,c.c_void_p]
    metrics=c.create_string_buffer(128)
    with control_font_dc(hwnd) as dc:assert gdi.GetTextMetricsW(dc,c.byref(metrics))
    text_height=struct.unpack_from('<i',metrics.raw,0)[0]
    assert gui.SendMessage(hwnd,0x154,-1,0)>=text_height+2
    assert gui.SendMessage(hwnd,0x154,0,0)>=text_height+2


def assert_layout(dialog):
    """Visible content must fit without collisions, in either language."""
    width,height=gui.GetClientRect(dialog)[2:]
    controls=[]
    def child(hwnd,_):
        if not gui.IsWindowVisible(hwnd):return
        kind=gui.GetClassName(hwnd)
        if kind not in ('Button','Static','Edit','ComboBox','msctls_hotkey32'):return
        left,top,right,bottom=gui.GetWindowRect(hwnd)
        left,top=gui.ScreenToClient(dialog,(left,top));right,bottom=gui.ScreenToClient(dialog,(right,bottom))
        control=gui.GetDlgCtrlID(hwnd)
        assert 0<=left<right<=width and 0<=top<bottom<=height,(control,(left,top,right,bottom),(width,height))
        if kind=='Static' and gui.GetWindowText(hwnd):
            user=c.WinDLL('user32')
            user.DrawTextW.argtypes=[w.HDC,w.LPCWSTR,c.c_int,c.POINTER(w.RECT),w.UINT]
            text=gui.GetWindowText(hwnd);measured=w.RECT(0,0,right-left,0)
            with control_font_dc(hwnd) as dc:assert user.DrawTextW(dc,text,len(text),c.byref(measured),0x400|0x10|0x800)
            assert measured.right<=right-left and measured.bottom<=bottom-top,(control,text,(measured.right,measured.bottom),(right-left,bottom-top))
        if kind=='Button' and gui.GetWindowLong(hwnd,-16)&15==7:return  # Group frame contains its radio buttons.
        for other,rectangle in controls:
            x1,y1,x2,y2=rectangle
            assert min(right,x2)<=max(left,x1) or min(bottom,y2)<=max(top,y1),(control,other)
        controls.append((control,(left,top,right,bottom)))
    gui.EnumChildWindows(dialog,child,None)


def notice(app,excluded):
    popup=wait_for(lambda:next((h for h in dialogs(app) if h not in excluded and gui.GetWindowText(h)=='TrayIndicator'),None))
    def first_button():
        buttons=[]
        gui.EnumChildWindows(popup,lambda h,_:buttons.append(h) if gui.GetClassName(h)=='Button' and gui.IsWindowEnabled(h) else None,None)
        return buttons[0] if buttons else None
    button=wait_for(first_button)
    gui.PostMessage(button,win32con.BM_CLICK,0,0)
    wait_for(lambda:not gui.IsWindow(popup))


def ctrl_alt_b():
    for vk in [0x11,0x12,ord('B')]:win32api.keybd_event(vk,0,0,0)
    for vk in [ord('B'),0x12,0x11]:win32api.keybd_event(vk,0,2,0)


@preserve_startup
@preserve_numlock
def run(executable,output,ui_only=False):
    output.mkdir(parents=True,exist_ok=True)
    app=None;session=None;saved_cursor=gui.GetCursorPos();saved_keys={key:lock_state(key) for key in (0x14,0x90,0x91)}
    def stop():
        nonlocal app,session
        if session:session.detach();session=None
        if app:app.close();app=None
    try:
        with tempfile.TemporaryDirectory(prefix='TrayIndicator-extended-') as temporary,ExitStack() as cleanup:
            cleanup.callback(stop)
            folder=Path(temporary)
            app=App(executable,folder).start()
            basic,advanced=open_advanced(app)
            bw,bh=gui.GetClientRect(basic)[2:];aw,ah=gui.GetClientRect(advanced)[2:]
            assert bw*bh<aw*ah*.85,('Basic settings should fit its smaller content',bw,bh,aw,ah)
            assert font_signature(basic)==font_signature(advanced)
            assert font_signature(gui.GetDlgItem(basic,1026))==font_signature(gui.GetDlgItem(advanced,1101))
            assert not has_control(basic,1035), 'General settings must not open another settings dialog'
            assert_fit(basic)
            assert not has_control(advanced,1135) and not has_control(advanced,1137)
            for language in [0x8010,0x8011]:
                gui.SendMessage(app.main,0x111,language,0)
                page(app,advanced,0);assert_fit(basic);assert_layout(advanced)
                gui.RedrawWindow(advanced,None,None,0x185);time.sleep(.3)
                ImageGrab.grab(bbox=gui.GetWindowRect(advanced)).save(output/f'settings-{language:x}.png')
                page_sizes=[]
                for index in range(6):
                    page(app,advanced,index);assert_fit(advanced);assert_layout(advanced)
                    page_sizes.append(gui.GetClientRect(advanced)[2:])
                    if index==1:
                        for control in [1101,1102,1103,1107]:combo_height(advanced,control)
                    gui.RedrawWindow(advanced,None,None,0x185);time.sleep(.1)
                    ImageGrab.grab(bbox=gui.GetWindowRect(advanced)).save(output/f'advanced-{language:x}-{index}.png')
                assert len(set(page_sizes))==1,('Every settings tab must use the same window size',page_sizes)
                page(app,advanced,1);combo=gui.GetDlgItem(advanced,1101);gui.SendMessage(combo,0x14f,1,0);time.sleep(.1)
                ImageGrab.grab(bbox=gui.GetWindowRect(advanced)).save(output/f'dropdown-{language:x}.png');gui.SendMessage(combo,0x14f,0,0)
            dismiss(advanced)
            # Language changes are intentional; no-op advanced OK must leave the file untouched.
            before=((folder/'config.ini').read_bytes(),(folder/'config.ini').stat().st_mtime_ns)
            basic,advanced=open_advanced(app);dismiss(advanced,True)
            assert ((folder/'config.ini').read_bytes(),(folder/'config.ini').stat().st_mtime_ns)==before
            print('PASS: compact content-sized dialogs; shared font/control heights; no overlaps or clipping; bilingual pages/dropdowns and unchanged OK.',flush=True)
            about=app.dialog(0x8007)
            for language,developer,based_on,prefix in [(0x8011,'Developer: LmTec','Based on: KeyboardIndicator','References:'),(0x8010,'开发：LmTec','基于：KeyboardIndicator','参考：')]:
                gui.SendMessage(app.main,0x111,language,0)
                assert gui.GetWindowText(gui.GetDlgItem(about,1040))==developer
                assert gui.GetWindowText(gui.GetDlgItem(about,1041))==based_on
                references=gui.GetWindowText(gui.GetDlgItem(about,1042));assert references.startswith(prefix)
                for project in ['HaloBattery','Battery-Indicator-for-Windows','CaplockNumlock','JXT-Lock-Indicator','KeySentry']:assert project in references
                children=[];gui.EnumChildWindows(about,lambda h,_:children.append(h),None)
                assert {gui.GetDlgCtrlID(h) for h in children}=={1,1040,1041,1042,1044,1045,1046},'About must include app icon, version, attribution and OK'
                assert gui.GetWindowText(gui.GetDlgItem(about,1046)).endswith('1.1.0.0')
                assert gui.SendMessage(gui.GetDlgItem(about,1044),0x171,0,0)
                assert len(references.splitlines())==6,references
                assert font_signature(about)==font_signature(gui.GetDlgItem(about,1040))
                assert_fit(about);assert_layout(about);time.sleep(.3)
                ImageGrab.grab(bbox=gui.GetWindowRect(about)).save(output/f'about-{language:x}.png')
            dismiss(about,True)
            print('PASS: banner-free bilingual About; developer/base/reference fields wrap without clipping.',flush=True)
            stop()
            (folder/'config.ini').unlink()
            app=App(executable,folder).start()
            gui.SendMessage(app.main,0x8006,0,0)
            basic,advanced=open_advanced(app)
            original_width=gui.GetClientRect(app.main)[2]
            set_number(advanced,1104,150)
            gui.SendMessage(advanced,0x111,1118,0)
            wait_for(lambda:gui.IsWindowVisible(app.main))
            assert gui.GetClientRect(app.main)[2]>original_width,(original_width,gui.GetClientRect(app.main))
            dismiss(advanced)
            assert not (folder/'config.ini').exists()
            assert not gui.IsWindowVisible(app.main)
            basic,advanced=open_advanced(app);dismiss(advanced,True)
            assert not (folder/'config.ini').exists()
            print('PASS: fresh advanced Cancel, preview and unchanged OK do not create config.',flush=True)
            basic,advanced=open_advanced(app)
            app.set_check(basic,1022,False);set_number(advanced,1130,31)
            page(app,advanced,3);page(app,advanced,0)
            assert gui.SendMessage(gui.GetDlgItem(basic,1022),0xf0,0,0)==0
            dismiss(advanced);assert not (folder/'config.ini').exists()
            basic,advanced=open_advanced(app)
            assert gui.SendMessage(gui.GetDlgItem(basic,1022),0xf0,0,0)==1
            app.set_check(basic,1022,False);set_number(advanced,1130,31)
            dismiss(advanced,True)
            cfg=read_ini(folder/'config.ini')['Setting'];assert cfg['sound']=='0' and cfg['lowbatterythreshold']=='31'
            (folder/'config.ini').unlink();stop();app=App(executable,folder).start()
            print('PASS: all six tabs preserve edits; Cancel discards all edits; OK commits general and battery settings together.',flush=True)

            gui.PostMessage(app.main,0x111,0x8023,0)
            # Open through the actual battery menu command, without settings navigation.
            device_panel=wait_for(lambda:next((h for h in dialogs(app) if has_control(h,1200)),None))
            assert not has_control(device_panel,1204)
            ImageGrab.grab(bbox=gui.GetWindowRect(device_panel)).save(output/'device-panel.png')
            dismiss(device_panel)
            print('PASS: device battery panel opens directly and has no settings button.',flush=True)
            if ui_only:
                stop();app=App(executable,folder).start(skin=True)
                basic,advanced=open_advanced(app)
                assert gui.IsWindowVisible(gui.GetDlgItem(basic,1021)) and gui.GetClientRect(basic)[3]>bh
                assert_fit(basic);assert_layout(advanced);dismiss(advanced)
                assert not (folder/'config.ini').exists()
                print('PASS: custom skin row is allocated only when a skin is available.',flush=True)
                print('UI VERIFIED',flush=True)
                return
            session=frida.attach(app.process.pid);script=session.create_script(HOOK);events=[]
            script.on('message',lambda message,data:events.append(message['payload']) if message['type']=='send' else (_ for _ in ()).throw(AssertionError(message)))
            script.load()
            basic,advanced=open_advanced(app)
            gui.SendMessage(gui.GetDlgItem(advanced,1101),0x14e,1,0)
            gui.SendMessage(gui.GetDlgItem(advanced,1102),0x14e,1,0)
            gui.SendMessage(gui.GetDlgItem(advanced,1107),0x14e,2,0)
            for control,value in [(1104,125),(1105,85),(1106,500),(1125,0),(1130,35),(1131,5)]:set_number(advanced,control,value)
            set_number(advanced,1130,99);gui.PostMessage(advanced,0x111,1,0);notice(app,[basic,advanced,app.main]);assert gui.IsWindow(advanced)
            assert not (folder/'config.ini').exists();set_number(advanced,1130,35)
            for control,value in [(1116,True),(1120,True),(1126,True),(1133,True),(1134,False)]:app.set_check(advanced,control,value)
            app.set_check(basic,1022,False);app.set_check(basic,1023,False)
            user=c.WinDLL('user32');assert user.RegisterHotKey(None,0x731,3,ord('B'))
            try:
                gui.PostMessage(advanced,0x111,1,0);notice(app,[basic,advanced,app.main]);assert gui.IsWindow(advanced)
                assert not (folder/'config.ini').exists()
            finally:user.UnregisterHotKey(None,0x731)
            dismiss(advanced,True)
            cfg=read_ini(folder/'config.ini')['Setting']
            for key,value in {'osdmode':'1','osdlayout':'1','osdscale':'125','osdopacity':'85','osdduration':'500','independenttray':'1','hotkeyenabled':'1','lowbatterythreshold':'35','batteryrefreshseconds':'5','batteryhistory':'0'}.items():assert cfg[key]==value,(key,cfg)
            wait_for(lambda:gui.IsWindowVisible(app.main));time.sleep(1)
            assert gui.IsWindowVisible(app.main)
            rect=gui.GetWindowRect(app.main);assert rect[2]-rect[0]>rect[3]-rect[1]
            assert not (gui.GetWindowLong(app.main,-20)&0x20)
            screenshot(app.main,output/'osd-horizontal-dark.png')
            gui.SendMessage(app.main,0x111,0x8011,0);screenshot(app.main,output/'osd-horizontal-en.png')
            gui.SendMessage(app.main,0x111,0x8010,0)
            assert all(any(e.get('id')==i and e.get('op')==0 for e in events) for i in (3,4,5)),events
            assert any(e.get('id')==1 and e.get('op')==2 for e in events),events
            before_num=lock_state(0x90);gui.PostMessage(app.main,0x8000,4,0x202);wait_for(lambda:lock_state(0x90)!=before_num)
            time.sleep(.2)
            num_icons=[event for event in events if event.get('id')==4 and event.get('op') in (0,1)]
            assert num_icons[-1]['tip'].endswith('开' if lock_state(0x90) else '关'),num_icons[-1]
            print('PASS: invalid ranges/hotkey conflicts do not save; advanced values persist; persistent horizontal OSD; separate icons and click-to-toggle.',flush=True)
            # Dragging writes only the completed move and clamps to a real monitor after restart.
            center=((rect[0]+rect[2])//2,(rect[1]+rect[3])//2);win32api.SetCursorPos(center)
            gui.SendMessage(app.main,0x201,1,0);win32api.SetCursorPos((center[0]+37,center[1]+29));gui.SendMessage(app.main,0x200,1,0);gui.SendMessage(app.main,0x202,0,0)
            cfg=read_ini(folder/'config.ini')['Setting'];assert cfg['osdcustomposition']=='1' and cfg['osdmonitor']
            assert cfg['osdscale']=='125',cfg
            ctrl_alt_b()
            device_panel=wait_for(lambda:next((h for h in dialogs(app) if has_control(h,1200)),None))
            assert not has_control(device_panel,1204), 'The device panel must have no settings navigation'
            screenshot(device_panel,output/'device-panel.png')
            gui.SendMessage(device_panel,0x111,1203,0)
            time.sleep(.2);calls=script.exports_sync.count();gui.SendMessage(app.main,0x111,0x8021,0);time.sleep(.3)
            assert script.exports_sync.count()==calls
            gui.SendMessage(device_panel,0x111,1203,0);wait_for(lambda:script.exports_sync.count()>calls)
            dismiss(device_panel)
            print('PASS: drag position saved; registered Ctrl+Alt+B opens panel; pause blocks scans and resume restarts them.',flush=True)
            script.exports_sync.fail(True)
            manual=lock_state(0x90)
            gui.SendMessage(app.main,0x218,0x12,0)
            wait_for(lambda:any(e.get('hookFailed') for e in events))
            assert lock_state(0x90)==manual,'resume must not reapply startup Num Lock preference'
            count=len(events);toggle(0x90)
            wait_for(lambda:sum(e.get('op')==1 and e.get('id')==4 for e in events[count:])>0,timeout=3)
            gui.SendMessage(app.main,0x2b1,8,0);time.sleep(.4)
            assert lock_state(0x90)!=manual
            print('PASS: power/session recovery preserves manual Num Lock; failed hook enables polling fallback.',flush=True)
            script.exports_sync.fail(False)
            stop();app=App(executable,folder).start()
            basic,advanced=open_advanced(app)
            assert control_text(advanced,1104)=='125',(control_text(advanced,1104),read_ini(folder/'config.ini'))
            assert control_text(advanced,1130)=='35'
            assert gui.SendMessage(gui.GetDlgItem(advanced,1101),0x147,0,0)==1
            dismiss(advanced)
            assert gui.IsWindowVisible(app.main)
            print('PASS: advanced settings and persistent OSD survive restart; graceful close.',flush=True)
            basic,advanced=open_advanced(app)
            gui.SendMessage(gui.GetDlgItem(advanced,1101),0x14e,2,0)
            gui.SendMessage(gui.GetDlgItem(advanced,1102),0x14e,2,0)
            gui.SendMessage(gui.GetDlgItem(advanced,1103),0x14e,1,0)
            for control in [1112,1116]:app.set_check(advanced,control,False)
            gui.SendMessage(advanced,0x111,1117,0)
            dismiss(advanced,True)
            for key in [0x14,0x90]:
                if lock_state(key):toggle(key)
            wait_for(lambda:not gui.IsWindowVisible(app.main))
            toggle(0x14);wait_for(lambda:gui.IsWindowVisible(app.main));height=gui.GetClientRect(app.main)[3]
            toggle(0x90);wait_for(lambda:gui.GetClientRect(app.main)[3]>height)
            assert gui.GetWindowLong(app.main,-20)&0x20
            time.sleep(.8);assert gui.IsWindowVisible(app.main)
            screenshot(app.main,output/'osd-vertical-enabled.png')
            toggle(0x14);toggle(0x90);wait_for(lambda:not gui.IsWindowVisible(app.main))
            basic,advanced=open_advanced(app)
            gui.SendMessage(gui.GetDlgItem(advanced,1101),0x14e,0,0);app.set_check(advanced,1113,True)
            dismiss(advanced,True)
            time.sleep(1);assert gui.IsWindowVisible(app.main)
            print('PASS: vertical layout follows enabled keys, all-off hides, click-through, pointer-display choice and per-key pinning.',flush=True)
    finally:
        stop()
        for key,state in saved_keys.items():
            if lock_state(key)!=state:toggle(key)
        win32api.SetCursorPos(saved_cursor)
    print('EXTENDED VERIFIED',flush=True)


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--exe',type=Path,required=True);parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--ui-only',action='store_true')
    args=parser.parse_args();run(args.exe.resolve(),args.output.resolve(),args.ui_only)
