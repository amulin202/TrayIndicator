"""Exercise key blocking, boss-key recovery and actual endpoint mute status in Win32."""
import argparse
import ctypes as c
from ctypes import wintypes as w
from pathlib import Path
import struct
import tempfile
import threading
import time
import uuid
from contextlib import ExitStack
import frida
import win32api
import win32con
import win32gui as gui
from PIL import ImageGrab
from verify import App,wait_for,kernel,read_ini,lock_state,toggle
from verify_extended import open_advanced,dismiss,page,set_number
from probe_scroll import Endpoint
from test_desktop_state import preserve_numlock,preserve_startup

TAG=0x715401
user=c.WinDLL("user32")
user.GetPropW.argtypes=[w.HWND,w.LPCWSTR];user.GetPropW.restype=w.HANDLE
HOOK=r'''
const seen=new Set();
function watch(callback){
 if(seen.has(callback.toString()))return;seen.add(callback.toString());
 Interceptor.attach(callback,{
  onEnter(args){this.key=0;if(args[0].toInt32()!==0)return;const key=args[2];
   if(key.add(16).readPointer().toUInt32()!==0x715401)return;
   this.key=key.readU32();this.message=args[1].toUInt32();key.add(8).writeU32(key.add(8).readU32()&~0x10);
  },onLeave(ret){if(this.key)send({key:this.key,message:this.message,blocked:ret.toInt32()===1});}
 });send({hook:true});
}
Interceptor.attach(Process.getModuleByName('user32.dll').getExportByName('SetWindowsHookExW'),{
 onEnter(args){if(args[0].toInt32()===13)watch(args[1]);}
});
const plus=Process.getModuleByName('gdiplus.dll');const getColor=new NativeFunction(plus.getExportByName('GdipGetPenColor'),'int',['pointer','pointer'],Process.pointerSize===4?'stdcall':'win64');
const getFill=new NativeFunction(plus.getExportByName('GdipGetSolidFillColor'),'int',['pointer','pointer'],Process.pointerSize===4?'stdcall':'win64');
Interceptor.attach(plus.getExportByName('GdipFillPolygon'),{onEnter(args){const color=Memory.alloc(4);if(getFill(args[1],color)!==0)return;const value=color.readU32();if(value===0xffc83241)send({audioMuted:true});else if(value===0xff232a32||value===0xffebeff5)send({audioMuted:false});}});
Interceptor.attach(plus.getExportByName('GdipDrawLine'),{onEnter(args){const color=Memory.alloc(4);if(getColor(args[1],color)!==0)return;const value=color.readU32();
 if(value===0xffc83241)send({audioMuted:true});else if(value===0xff232a32||value===0xffebeff5)send({audioMuted:false});}});
Interceptor.attach(Process.getModuleByName('user32.dll').getExportByName('DrawTextW'),{
 onEnter(args){if(args[1].isNull())return;const text=args[1].readUtf16String();
  if(['Muted','Sound on','已静音','声音已开启'].includes(text))send({muteText:text});}
});
'''


class Fixture:
    def __init__(self,title):
        self.title=title;self.ready=threading.Event();self.keys=[];self.hwnd=None
        self.thread=threading.Thread(target=self.run,daemon=True);self.thread.start()
        assert self.ready.wait(5)
    def run(self):
        def procedure(hwnd,message,wp,lp):
            if message in (0x100,0x101,0x104,0x105):self.keys.append((message,wp))
            if message==0x2:gui.PostQuitMessage(0);return 0
            return gui.DefWindowProc(hwnd,message,wp,lp)
        wc=gui.WNDCLASS();wc.hInstance=win32api.GetModuleHandle(None);wc.lpszClassName='TrayPrivacy'+uuid.uuid4().hex;wc.lpfnWndProc=procedure
        atom=gui.RegisterClass(wc)
        self.hwnd=gui.CreateWindowEx(0,atom,self.title,win32con.WS_OVERLAPPEDWINDOW|win32con.WS_VISIBLE,120,120,400,220,0,0,wc.hInstance,None)
        self.ready.set();gui.PumpMessages();gui.UnregisterClass(atom,wc.hInstance)
    def close(self):
        if gui.IsWindow(self.hwnd):gui.PostMessage(self.hwnd,0x10,0,0)
        self.thread.join(3)


def check_key(app,dialog,name,enabled=True):
    view=gui.GetDlgItem(dialog,1301);remote=kernel.VirtualAllocEx(app.handle,None,256,0x3000,0x04);assert remote
    try:
        find=struct.pack('<I4xQ',2,remote+64) if app.pointer_size==8 else struct.pack('<II',2,remote+64)
        raw=find.ljust(64,b'\0')+(name+'\0').encode('utf-16le');size=c.c_size_t()
        assert kernel.WriteProcessMemory(app.handle,c.c_void_p(remote),raw,len(raw),c.byref(size))
        index=gui.SendMessage(view,0x1053,-1,remote);assert index>=0,(name,index)
        raw=struct.pack('<5I',0,0,0,0x2000 if enabled else 0x1000,0xf000)
        assert kernel.WriteProcessMemory(app.handle,c.c_void_p(remote),raw,len(raw),c.byref(size))
        assert gui.SendMessage(view,0x102b,index,remote)
    finally:kernel.VirtualFreeEx(app.handle,c.c_void_p(remote),0,0x8000)


def emit(key,up=False,physical=True):
    win32api.keybd_event(key,0,2 if up else 0,TAG if physical else 0)
    time.sleep(.06)


def boss_hotkey():
    for key in (0x11,0x12,0x10,0x79):emit(key,physical=False)
    for key in (0x79,0x10,0x12,0x11):emit(key,True,False)


@preserve_startup
@preserve_numlock
def run(executable,output):
    output.mkdir(parents=True,exist_ok=True)
    fixture=Fixture('TrayIndicator privacy fixture '+uuid.uuid4().hex)
    endpoint=Endpoint();original_mute=endpoint.muted();original_scroll=lock_state(0x91);cursor=gui.GetCursorPos();app=None;session=None
    try:
        with tempfile.TemporaryDirectory(prefix='TrayIndicator-privacy-') as directory,ExitStack() as cleanup:
            cleanup.callback(lambda:app.close() if app else None)
            folder=Path(directory);app=App(executable,folder).start('[Setting]\nAutoStart=0\nSound=0\nDisplay=0\nControl=0\n')
            basic,settings=open_advanced(app)
            app.set_check(settings,1300,True);check_key(app,settings,'F8');app.set_check(settings,1320,True);app.set_check(settings,1323,False)
            gui.SendMessage(gui.GetDlgItem(settings,1321),0x401,0x0779,0)
            gui.SendMessage(gui.GetDlgItem(settings,1325),0x0c,0,fixture.title.swapcase())
            dismiss(settings,True)
            cfg=read_ini(folder/'config.ini')['Setting']
            assert cfg['disablekeys']=='1' and cfg['disabledkeys']=='119' and cfg['bossenabled']=='1' and cfg['bosstitle0']==fixture.title.swapcase()
            boss_hotkey();wait_for(lambda:not gui.IsWindowVisible(fixture.hwnd))
            journal=folder/'data'/'hidden-windows.txt';assert journal.exists()
            assert user.GetPropW(fixture.hwnd,'TrayIndicator.HiddenWindow')
            boss_hotkey();wait_for(lambda:gui.IsWindowVisible(fixture.hwnd));wait_for(lambda:not journal.exists())
            gui.SendMessage(app.main,0x111,0x8031,0);gui.SendMessage(app.main,0x111,0x8031,0)
            time.sleep(.3);wait_for(lambda:gui.IsWindowVisible(fixture.hwnd));wait_for(lambda:not journal.exists())
            # Preserve maximized state and support explicit tray recovery.
            gui.ShowWindow(fixture.hwnd,win32con.SW_MAXIMIZE);time.sleep(.1)
            gui.PostMessage(app.main,0x111,0x8031,0);wait_for(lambda:not gui.IsWindowVisible(fixture.hwnd))
            gui.PostMessage(app.main,0x111,0x8032,0);wait_for(lambda:gui.IsWindowVisible(fixture.hwnd))
            wait_for(lambda:not journal.exists())
            assert gui.GetWindowPlacement(fixture.hwnd)[1]==win32con.SW_SHOWMAXIMIZED
            gui.ShowWindow(fixture.hwnd,win32con.SW_RESTORE)
            # A normal exit restores every tracked target.
            gui.PostMessage(app.main,0x111,0x8031,0);wait_for(lambda:not gui.IsWindowVisible(fixture.hwnd))
            app.close();wait_for(lambda:gui.IsWindowVisible(fixture.hwnd))
            app=App(executable,folder).start()
            gui.PostMessage(app.main,0x111,0x8031,0);wait_for(lambda:not gui.IsWindowVisible(fixture.hwnd))
            # Terminate only the isolated test instance, while the fixture survives.
            app.process.terminate();app.process.wait(3);app.expected_exit=app.process.returncode;app.close()
            assert journal.exists();app=App(executable,folder).start();wait_for(lambda:gui.IsWindowVisible(fixture.hwnd));wait_for(lambda:not journal.exists())
            assert not user.GetPropW(fixture.hwnd,'TrayIndicator.HiddenWindow')
            print('PASS: configured boss hotkey; case-insensitive title targets; maximized-state preservation; tray, exit and crash-restart recovery.',flush=True)

            events=[];session=frida.attach(app.process.pid);script=session.create_script(HOOK)
            def message(item,data):
                assert item['type']=='send',item
                events.append(item['payload'])
            script.on('message',message);script.load()
            gui.SendMessage(app.main,0x218,0x12,0);wait_for(lambda:any(event.get('hook') for event in events))
            gui.SetWindowPos(fixture.hwnd,win32con.HWND_TOPMOST,100,100,400,220,win32con.SWP_NOACTIVATE)
            win32api.SetCursorPos((200,112));win32api.mouse_event(win32con.MOUSEEVENTF_LEFTDOWN,0,0,0,0);win32api.mouse_event(win32con.MOUSEEVENTF_LEFTUP,0,0,0,0)
            wait_for(lambda:gui.GetForegroundWindow()==fixture.hwnd)
            before=len(fixture.keys);emit(0x77);emit(0x77,True)
            wait_for(lambda:len([event for event in events if event.get('key')==0x77])>=2)
            assert all(event['blocked'] for event in events if event.get('key')==0x77)
            assert not any(key==0x77 for _,key in fixture.keys[before:])
            # Generated input bypasses physical key blocking, as in KeySentry.
            emit(0x77,physical=False);emit(0x77,True,False)
            wait_for(lambda:any(key==0x77 for _,key in fixture.keys[before:]))
            gui.PostMessage(app.main,0x111,0x8030,0);wait_for(lambda:read_ini(folder/'config.ini')['Setting']['disablekeys']=='0')
            events.clear();emit(0x77)  # Already delivered press must keep its release.
            gui.PostMessage(app.main,0x111,0x8030,0);wait_for(lambda:read_ini(folder/'config.ini')['Setting']['disablekeys']=='1')
            emit(0x77,True);assert not any(event['blocked'] for event in events if event.get('key')==0x77)
            events.clear();emit(0x77)
            gui.PostMessage(app.main,0x111,0x8030,0);wait_for(lambda:read_ini(folder/'config.ini')['Setting']['disablekeys']=='0')
            emit(0x77,True);assert all(event['blocked'] for event in events if event.get('key')==0x77)
            print('PASS: simulated physical key press/release blocked; generated input allowed; disabling/enabling while held preserves paired releases.',flush=True)

            basic,settings=open_advanced(app);app.set_check(basic,1024,True);app.set_check(basic,1032,True);dismiss(settings,True)
            # Query the actual endpoint after the event and compare the rendered state.
            for language in (0x8011,0x8010):
                gui.SendMessage(app.main,0x111,language,0)
                for expected in (True,False):
                    endpoint.set_mute(not expected);events.clear();emit(0xad);emit(0xad,True)
                    wait_for(lambda:endpoint.muted()==expected)
                    label=('Muted' if expected else 'Sound on') if language==0x8011 else ('已静音' if expected else '声音已开启')
                    wait_for(lambda:any(event.get('audioMuted') is expected for event in events))
                    assert not any('muteText' in event for event in events),'Audio state must use graphics instead of text'
                    wait_for(lambda:lock_state(0x91)==endpoint.muted())
                    time.sleep(.15)
                    ImageGrab.grab(bbox=gui.GetWindowRect(app.main)).save(output/f'mute-{language:x}-{int(expected)}.png')
            basic,settings=open_advanced(app);app.set_check(settings,1119,False);dismiss(settings,True)
            events.clear();emit(0xad);emit(0xad,True);time.sleep(.3)
            assert not any('audioMuted' in event for event in events)
            wait_for(lambda:lock_state(0x91)==endpoint.muted())
            print('PASS: physical mute route reads actual endpoint state; graphical mute/unmute OSD; Scroll Lock synchronization; independent mute-display switch.',flush=True)
    finally:
        if session:session.detach()
        if app:app.close()
        # Restore the isolated fixture even if a test assertion interrupted recovery.
        if gui.IsWindow(fixture.hwnd):gui.ShowWindow(fixture.hwnd,win32con.SW_SHOWNOACTIVATE)
        fixture.close();
        if lock_state(0x91)!=original_scroll:toggle(0x91)
        endpoint.set_mute(original_mute);endpoint.close();win32api.SetCursorPos(cursor)


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--exe',type=Path,required=True);parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args();run(args.exe.resolve(),args.output.resolve())
