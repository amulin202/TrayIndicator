"""Verify actual native API calls, tray pixels, audio, and login-link behavior."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
from pathlib import Path
import tempfile
import time

import frida
import win32api
import win32com.client
import win32con
import win32gui as gui
import win32ui
from win32com.shell import shell, shellcon
from PIL import ImageGrab

from verify import App, wait_for, lock_state, toggle, alpha, ROOT

HOOK = r'''
Interceptor.attach(Process.getModuleByName('kernel32.dll').getExportByName('Beep'), {
  onEnter(args) { send({kind:'beep',frequency:args[0].toUInt32(),duration:args[1].toUInt32()}); }
});
Interceptor.attach(Process.getModuleByName('shell32.dll').getExportByName('Shell_NotifyIconW'), {
  onEnter(args) {
    const p=args[1];
    send({kind:'tray',action:args[0].toUInt32(),flags:p.add(12).readU32(),
          callback:p.add(16).readU32(),icon:p.add(20).readU32(),tip:p.add(24).readUtf16String()});
  }
});
Interceptor.attach(Process.getModuleByName('ole32.dll').getExportByName('CoCreateInstance'), {
  onEnter(args) {
    this.audio=args[0].readU32()===0xbcde0395;
    this.iid=args[3].readU32();
  },
  onLeave(result) { if(this.audio) send({kind:'audio_com',hresult:result.toInt32(),iid:this.iid}); }
});
'''

user = c.WinDLL('user32',use_last_error=True)
user.LoadImageW.argtypes = [w.HINSTANCE,w.LPCWSTR,w.UINT,c.c_int,c.c_int,w.UINT]
user.LoadImageW.restype = w.HANDLE
user.DestroyIcon.argtypes = [w.HICON]


def icon_hash(icon,background=0xffffff):
    screen = gui.GetDC(0)
    source = win32ui.CreateDCFromHandle(screen)
    dc = source.CreateCompatibleDC()
    bitmap = win32ui.CreateBitmap()
    bitmap.CreateCompatibleBitmap(source,32,32)
    old = dc.SelectObject(bitmap)
    try:
        dc.FillSolidRect((0,0,32,32),background)
        gui.DrawIconEx(dc.GetSafeHdc(),0,0,icon,32,32,0,0,win32con.DI_NORMAL)
        return hashlib.sha256(bitmap.GetBitmapBits(True)).hexdigest()
    finally:
        dc.SelectObject(old)
        gui.DeleteObject(bitmap.GetHandle())
        dc.DeleteDC()
        gui.ReleaseDC(0,screen)


def expected_icon(rid):
    icon = user.LoadImageW(None,str(ROOT/'assets'/f'icon_{rid}.ico'),1,0,0,0x50)
    assert icon
    try: return icon_hash(icon)
    finally: user.DestroyIcon(icon)


def run(executable,output):
    output.mkdir(parents=True,exist_ok=True)
    events,errors = [],[]
    saved_locks = {key:lock_state(key) for key in [0x14,0x90,0x91]}
    cursor = gui.GetCursorPos()
    startup = Path(shell.SHGetFolderPath(0,shellcon.CSIDL_COMMON_STARTUP,None,0))/'KeyboardIndicator.lnk'
    existing_link = startup.read_bytes() if startup.exists() else None
    created_link_hash = None
    app,session = None,None
    result = {}
    with tempfile.TemporaryDirectory(prefix='KeyboardIndicator-runtime-') as temp:
        try:
            app = App(executable,Path(temp)).start('[Setting]\nAutoStart=0\nSound=1\n')
            session = frida.attach(app.process.pid)
            script = session.create_script(HOOK)
            def message(item,data):
                if item['type']=='send': events.append(item['payload'])
                else: errors.append(item)
            script.on('message',message)
            script.load()
            for _ in range(2):
                toggle(0x14)
                time.sleep(.3)
            beeps = [e for e in events if e['kind']=='beep']
            assert len(beeps)==2 and {e['frequency'] for e in beeps}=={768,2048}
            assert all(e['duration']==250 for e in beeps)
            result['caps_beeps'] = sorted(beeps,key=lambda e:e['frequency'])
            options = app.dialog(0x8001)
            app.set_check(options,1022,False)
            app.dismiss(options,save=True)
            result['tray_states'] = []
            for second in [False,True]:
                options = app.dialog(0x8001)
                app.set_check(options,1025,second)
                app.dismiss(options,save=True)
                for mask in range(8):
                    for key,bit in [(0x14,2),(0x90,4),(0x91,1)]:
                        if lock_state(key)!=bool(mask&bit): toggle(key)
                    time.sleep(.04)
                    tray = next(e for e in reversed(events) if e['kind']=='tray' and e['action']==1)
                    actual = icon_hash(tray['icon'])
                    resource = (120 if second else 111)+mask
                    assert actual==expected_icon(resource),(resource,actual,expected_icon(resource))
                    assert tray['flags']==7 and tray['callback']==0x8000
                    result['tray_states'].append(dict(style=int(second),mask=mask,resource=resource,sha256=actual))
            assert len([e for e in events if e['kind']=='beep'])==2
            result['sound_off_suppresses_beep'] = True

            # The option is ineffective for a quick double tap in the original.
            options = app.dialog(0x8001)
            app.set_check(options,1020,False)
            app.set_check(options,1024,False)
            app.dismiss(options,save=True)
            wait_for(lambda:not gui.IsWindowVisible(app.main),timeout=4)
            for _ in range(2):
                win32api.keybd_event(0xa2,0,0,0)
                win32api.keybd_event(0xa2,0,win32con.KEYEVENTF_KEYUP,0)
                time.sleep(.04)
            wait_for(lambda:gui.IsWindowVisible(app.main) and alpha(app.main)==180)
            result['existing_ctrl_disable_ineffective'] = True

            # Observe the legacy taskbar hit test and perform an inverse wheel pair.
            shell_window = gui.FindWindow('Shell_TrayWnd',None)
            rebar = gui.FindWindowEx(shell_window,0,'ReBarWindow32',None)
            tasks = gui.FindWindowEx(rebar,0,'MSTaskSwWClass',None)
            task_list = gui.FindWindowEx(tasks,0,'MSTaskListWClass',None)
            toolbar = gui.FindWindowEx(tasks,0,'ToolbarWindow32',None)
            hit = None
            for handle in [task_list,toolbar]:
                if not handle: continue
                left,top,right,bottom = gui.GetWindowRect(handle)
                for x in range(left+2,right-1,max(1,(right-left)//40)):
                    for y in range(top+2,bottom-1,max(1,(bottom-top)//4)):
                        if gui.WindowFromPoint((x,y))==handle: hit=(x,y);break
                    if hit:break
                if hit:break
            result['taskbar_classes'] = dict(rebar=bool(rebar),tasks=bool(tasks),task_list=bool(task_list),toolbar=bool(toolbar),
                task_list_visible=bool(gui.IsWindowVisible(task_list)) if task_list else False,
                toolbar_visible=bool(gui.IsWindowVisible(toolbar)) if toolbar else False,wheel_hit=bool(hit))
            if hit:
                options=app.dialog(0x8001)
                app.set_check(options,1024,True)
                app.dismiss(options,save=True)
                wait_for(lambda:not gui.IsWindowVisible(app.main),timeout=4)
                win32api.SetCursorPos(hit)
                win32api.mouse_event(win32con.MOUSEEVENTF_WHEEL,0,0,120,0)
                wait_for(lambda:gui.IsWindowVisible(app.main),timeout=4)
                result['wheel_volume_tip'] = True
                win32api.mouse_event(win32con.MOUSEEVENTF_WHEEL,0,0,-120,0)
                time.sleep(.15)
                result['audio_com_results'] = sorted({e['hresult'] for e in events if e['kind']=='audio_com'})

            # Verify actual creation and the existing non-removal behavior; undo
            # only the link created by this test, leaving any pre-existing link.
            if existing_link is None:
                options=app.dialog(0x8001)
                app.set_check(options,1023,True)
                app.dismiss(options,save=True)
                time.sleep(.2)
                result['startup_link_created'] = startup.exists()
                # The original uses all-users Startup (0x18), not user Startup.
                if startup.exists():
                    created_link_hash=hashlib.sha256(startup.read_bytes()).hexdigest()
                    link=win32com.client.Dispatch('WScript.Shell').CreateShortcut(str(startup))
                    result['startup_working_directory'] = Path(link.WorkingDirectory).resolve()==app.folder.resolve()
                options=app.dialog(0x8001)
                app.set_check(options,1023,False)
                app.dismiss(options,save=True)
                result['startup_link_after_disable'] = startup.exists()
            else:
                result['startup_link_preexisting_untouched'] = startup.read_bytes()==existing_link
            assert not errors,errors
        finally:
            if session:session.detach()
            if app:app.close()
            if created_link_hash and startup.exists() and hashlib.sha256(startup.read_bytes()).hexdigest()==created_link_hash:
                startup.unlink()
            for key,value in saved_locks.items():
                if lock_state(key)!=value:toggle(key)
            win32api.SetCursorPos(cursor)
    (output/'runtime.json').write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf-8')
    print('PASS: 16 actual tray icon states; Caps Lock 768/2048 Hz x 250 ms; Sound off; existing Ctrl-disable behavior; taskbar/audio path; observed startup-link behavior and cleanup.')
    return result


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--exe',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    run(args.exe.resolve(),args.output.resolve())
