"""Exercise either executable through its real Win32 UI in a disposable folder.

Dependencies used for verification only: pefile, pywin32, Pillow.
The app itself and its build do not depend on these packages.
"""
from __future__ import annotations
import argparse
import configparser
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time
from contextlib import ExitStack,contextmanager

import pefile
import win32api
import win32con
import win32gui as gui
import win32process
import win32ui
from PIL import Image, ImageGrab

ROOT = Path(__file__).resolve().parents[1]
user = c.WinDLL('user32', use_last_error=True)
kernel = c.WinDLL('kernel32', use_last_error=True)
kernel.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
kernel.OpenProcess.restype = w.HANDLE
kernel.ReadProcessMemory.argtypes = [w.HANDLE, c.c_void_p, c.c_void_p, c.c_size_t, c.POINTER(c.c_size_t)]
kernel.WriteProcessMemory.argtypes = [w.HANDLE, c.c_void_p, c.c_void_p, c.c_size_t, c.POINTER(c.c_size_t)]
kernel.VirtualAllocEx.argtypes = [w.HANDLE, c.c_void_p, c.c_size_t, w.DWORD, w.DWORD]
kernel.VirtualAllocEx.restype = c.c_void_p
kernel.VirtualFreeEx.argtypes = [w.HANDLE, c.c_void_p, c.c_size_t, w.DWORD]
user.GetLayeredWindowAttributes.argtypes = [w.HWND, c.POINTER(w.DWORD), c.POINTER(c.c_ubyte), c.POINTER(w.DWORD)]
user.GetMenuStringW.argtypes = [w.HMENU, w.UINT, w.LPWSTR, c.c_int, w.UINT]
user.GetMenuItemCount.argtypes = [w.HMENU]
user.PrintWindow.argtypes = [w.HWND, w.HDC, w.UINT]

CHECKS = [1025,1022,1024,1023,1021,1026,1020,1031,1032,1033]
LOCATIONS = ['lt','mt','rt','ml','','mr','lb','mb','rb']


def wait_for(fn, timeout=4):
    limit = time.monotonic() + timeout
    while time.monotonic() < limit:
        result = fn()
        if result:
            return result
        time.sleep(.015)
    raise AssertionError('Timed out: ' + getattr(fn, '__name__', str(fn)))


def process_windows(pid):
    result = []
    def visit(hwnd, _):
        if win32process.GetWindowThreadProcessId(hwnd)[1] == pid:
            result.append(hwnd)
    gui.EnumWindows(visit, None)
    return result


@contextmanager
def control_font_dc(hwnd):
    """Measure with a local font created from the target control's LOGFONT.

    Selecting an HFONT owned by the application can fail in this process and
    silently leave the DC using its default font.
    """
    gdi=c.WinDLL('gdi32',use_last_error=True)
    gdi.GetObjectW.argtypes=[w.HGDIOBJ,c.c_int,c.c_void_p]
    gdi.CreateFontIndirectW.argtypes=[c.c_void_p];gdi.CreateFontIndirectW.restype=w.HGDIOBJ
    gdi.SelectObject.argtypes=[w.HDC,w.HGDIOBJ];gdi.SelectObject.restype=w.HGDIOBJ
    gdi.DeleteObject.argtypes=[w.HGDIOBJ]
    dc=gui.GetDC(hwnd);local=None;previous=None
    try:
        font=gui.SendMessage(hwnd,0x31,0,0)
        if font:
            data=c.create_string_buffer(92)
            assert gdi.GetObjectW(font,92,c.byref(data))==92
            local=gdi.CreateFontIndirectW(c.byref(data));assert local
            previous=gdi.SelectObject(dc,local);assert previous
        yield dc
    finally:
        if previous:gdi.SelectObject(dc,previous)
        if local:gdi.DeleteObject(local)
        gui.ReleaseDC(hwnd,dc)


def read_ini(file):
    raw = file.read_bytes()
    text = raw.decode('utf-16') if raw.startswith((b'\xff\xfe', b'\xfe\xff')) else raw.decode('mbcs')
    cp = configparser.ConfigParser(interpolation=None)
    cp.read_string(text)
    return {section: dict(cp.items(section)) for section in cp.sections()}


def snapshot(hwnd):
    origin = gui.ClientToScreen(hwnd, (0,0))
    controls = []
    def child(ch, _):
        rect = gui.GetWindowRect(ch)
        controls.append(dict(id=gui.GetDlgCtrlID(ch), klass=gui.GetClassName(ch),
            text=gui.GetWindowText(ch), rect=[rect[0]-origin[0],rect[1]-origin[1],rect[2]-origin[0],rect[3]-origin[1]],
            style=gui.GetWindowLong(ch,-16) & 0xffffffff,
            exstyle=gui.GetWindowLong(ch,-20) & 0xffffffff,
            visible=bool(gui.IsWindowVisible(ch)), enabled=bool(gui.IsWindowEnabled(ch)),
            checked=gui.SendMessage(ch,win32con.BM_GETCHECK,0,0)))
    gui.EnumChildWindows(hwnd, child, None)
    rect = gui.GetWindowRect(hwnd)
    return dict(title=gui.GetWindowText(hwnd),size=[rect[2]-rect[0],rect[3]-rect[1]],
                client=list(gui.GetClientRect(hwnd)),controls=controls)


class App:
    def __init__(self, executable, folder):
        self.folder = folder
        executable_info=pefile.PE(str(executable),fast_load=True)
        self.pointer_size=8 if executable_info.FILE_HEADER.Machine==0x8664 else 4
        executable_info.close()
        self.executable = folder / executable.name
        shutil.copyfile(executable,self.executable)
        self.process = None
        self.handle = None
        self.main = None
        self.expected_exit = 0

    def start(self, ini=None, skin=False,data_folder=None):
        config_file=(data_folder/'config.ini') if data_folder else (self.folder/'config.ini')
        if ini is not None:
            config_file.write_text(ini,encoding='utf-16')
        if skin:
            (self.folder/'skin').mkdir(exist_ok=True)
            for i, rid in enumerate([140,141,142,143,144,145,146,147,150,151,152,153,154,155,156,157]):
                shutil.copyfile(ROOT/'assets'/f'bitmap_{rid}.bmp',self.folder/'skin'/f'{i}.bmp')
        environment=os.environ.copy();environment['TRAYINDICATOR_DATA_DIR']=str(data_folder or self.folder/'data');environment['TRAYINDICATOR_CONFIG_PATH']=str(config_file)
        self.process = subprocess.Popen([str(self.executable)],cwd=self.folder,env=environment,
                                         stdout=subprocess.PIPE,stderr=subprocess.PIPE)
        def main_window():
            if self.process.poll() is not None:
                raise AssertionError(f'Process exited early: {self.process.returncode}')
            return next((h for h in process_windows(self.process.pid)
                         if gui.GetClassName(h) == '#32770' and not gui.GetWindowText(h)),None)
        self.main = wait_for(main_window)
        time.sleep(.12)
        self.handle = kernel.OpenProcess(0x438,False,self.process.pid)
        assert self.handle, c.get_last_error()
        self.base = win32process.EnumProcessModulesEx(int(self.handle),3)[0]
        return self

    def read(self,address,size):
        buf = c.create_string_buffer(size)
        done = c.c_size_t()
        assert kernel.ReadProcessMemory(self.handle,c.c_void_p(address),buf,size,c.byref(done)), c.get_last_error()
        return buf.raw[:done.value]

    def resources(self):
        pe = pefile.PE(str(self.executable))
        result = {}
        for typ in pe.DIRECTORY_ENTRY_RESOURCE.entries:
            for name in typ.directory.entries:
                for lang in name.directory.entries:
                    entry = lang.data.struct
                    data = self.read(self.base+entry.OffsetToData,entry.Size)
                    result[f'{typ.id}/{name.id}/{lang.id}'] = hashlib.sha256(data).hexdigest()
        pe.close()
        return result

    def dialog(self, command):
        gui.PostMessage(self.main,win32con.WM_COMMAND,command,0)
        return wait_for(lambda: next((h for h in process_windows(self.process.pid)
            if gui.GetClassName(h)=='#32770' and h!=self.main and gui.IsWindowVisible(h)),None))

    def dismiss(self,dialog,save=False):
        gui.PostMessage(dialog,win32con.WM_COMMAND,1 if save else 1002,0)
        wait_for(lambda: not gui.IsWindow(dialog))

    def set_check(self,dialog,control,checked):
        gui.SendMessage(gui.GetDlgItem(dialog,control),win32con.BM_SETCHECK,int(checked),0)

    def tooltips(self,dialog):
        tid = win32process.GetWindowThreadProcessId(dialog)[0]
        windows = []
        gui.EnumThreadWindows(tid,lambda h,p: windows.append(h),None)
        result = {}
        remote = kernel.VirtualAllocEx(self.handle,None,1024,0x3000,0x04)
        assert remote
        try:
            for hwnd in windows:
                if gui.GetClassName(hwnd) != 'tooltips_class32': continue
                fmt='<IIQQ4iQQQQ' if self.pointer_size==8 else '<12I'
                raw = struct.pack(fmt,56 if self.pointer_size==8 else 40,0,0,0,0,0,0,0,0,remote+256,0,0)
                size = c.c_size_t()
                kernel.WriteProcessMemory(self.handle,c.c_void_p(remote),raw,len(raw),c.byref(size))
                if gui.SendMessage(hwnd,0x400+58,0,remote):
                    info = struct.unpack(fmt,self.read(remote,struct.calcsize(fmt)))
                    control = gui.GetDlgCtrlID(info[3])
                    ptext = info[9]
                    if 0xffff < ptext < (1<<(self.pointer_size*8))-0xffff:
                        text = self.read(ptext,400).decode('utf-16le',errors='replace').split('\0',1)[0]
                        result[str(control)] = text
        finally:
            kernel.VirtualFreeEx(self.handle,c.c_void_p(remote),0,0x8000)
        if len(result) not in (20,21):
            print('TOOLTIP_DIAGNOSTIC',[(hex(h),gui.GetClassName(h),gui.SendMessage(h,0x400+13,0,0)) for h in windows if gui.GetClassName(h)=='tooltips_class32'],result)
        return result

    def menu(self):
        gui.PostMessage(self.main,0x8000,1,win32con.WM_RBUTTONDOWN)
        def menu_window():
            return next((h for h in process_windows(self.process.pid) if gui.GetClassName(h)=='#32768'),None)
        hwnd = wait_for(menu_window)
        menu = gui.SendMessage(hwnd,0x1e1,0,0)
        result = []
        for index in range(user.GetMenuItemCount(menu)):
            value = c.create_unicode_buffer(260)
            user.GetMenuStringW(menu,index,value,260,0x400)
            result.append(value.value)
        gui.PostMessage(self.main,win32con.WM_CANCELMODE,0,0)
        wait_for(lambda: not gui.IsWindowVisible(hwnd))
        return result

    def close(self):
        if self.process:
            for hwnd in process_windows(self.process.pid):
                try:
                    if hwnd != self.main and gui.GetClassName(hwnd)=='#32770':
                        gui.PostMessage(hwnd,win32con.WM_CLOSE,0,0)
                except Exception:
                    pass  # Closing one dialog can destroy other enumerated owned windows.
            if self.main and gui.IsWindow(self.main):
                gui.PostMessage(self.main,win32con.WM_COMMAND,0x8003,0)
            try:
                self.process.wait(4)
            except subprocess.TimeoutExpired:
                self.process.terminate()
                self.process.wait(4)
                raise AssertionError('Graceful exit timed out')
            observed_exit = self.process.returncode
            stdout,stderr = self.process.communicate()
            assert not stdout and not stderr, (stdout,stderr)
            self.process = None
            assert observed_exit == self.expected_exit, (observed_exit,self.expected_exit)
        if self.handle:
            kernel.CloseHandle(w.HANDLE(self.handle))
            self.handle = None


def screenshot(hwnd,file):
    # Normalize Windows' per-session keyboard focus cues for comparable images.
    gui.SendMessage(hwnd,0x128,1 | (3 << 16),0)
    time.sleep(.15)
    width,height = gui.GetClientRect(hwnd)[2:]
    source = win32ui.CreateDCFromHandle(gui.GetDC(hwnd))
    dc = source.CreateCompatibleDC()
    bitmap = win32ui.CreateBitmap()
    bitmap.CreateCompatibleBitmap(source,width,height)
    old = dc.SelectObject(bitmap)
    try:
        assert user.PrintWindow(hwnd,dc.GetSafeHdc(),1)
        image = Image.frombuffer('RGB',(width,height),bitmap.GetBitmapBits(True),'raw','BGRX',0,1)
        image.save(file)
    finally:
        dc.SelectObject(old)
        gui.DeleteObject(bitmap.GetHandle())
        dc.DeleteDC()
        gui.ReleaseDC(hwnd,source.GetSafeHdc())


def lock_state(key):
    gui.PumpWaitingMessages()
    return bool(win32api.GetKeyState(key) & 1)


def toggle(key):
    before = lock_state(key)
    win32api.keybd_event(key,0,0,0)
    win32api.keybd_event(key,0,win32con.KEYEVENTF_KEYUP,0)
    wait_for(lambda: lock_state(key) != before)


def alpha(hwnd):
    color,opacity,flags = w.DWORD(),c.c_ubyte(),w.DWORD()
    return opacity.value if user.GetLayeredWindowAttributes(hwnd,c.byref(color),c.byref(opacity),c.byref(flags)) else None


def run(executable,output):
    output.mkdir(parents=True,exist_ok=True)
    result = {}
    cursor = gui.GetCursorPos()
    saved_locks = {key:lock_state(key) for key in [0x14,0x90,0x91]}
    app,backdrop = None,None
    win32api.SetCursorPos((0,0))
    try:
        with tempfile.TemporaryDirectory(prefix='KeyboardIndicator-verify-') as temporary, ExitStack() as cleanup:
            cleanup.callback(lambda: app.close() if app else None)
            root = Path(temporary)
            default = root/'default'; default.mkdir()
            app = App(executable,default).start()
            result['resources'] = app.resources()
            result['menu'] = app.menu()
            options = app.dialog(0x8001)
            result['defaults'] = snapshot(options)
            result['tooltips'] = app.tooltips(options)
            screenshot(options,output/'options.png')
            assert len(result['defaults']['controls']) == 22
            assert len(result['tooltips']) == 21
            # Cancel keeps both live state and persistent settings unchanged.
            before = (default/'config.ini').read_bytes()
            for control in CHECKS:
                app.set_check(options,control,False)
            app.dismiss(options)
            options = app.dialog(0x8001)
            result['cancel_restores'] = snapshot(options) == result['defaults']
            assert result['cancel_restores'] and before == (default/'config.ini').read_bytes()
            app.dismiss(options)
            about = app.dialog(0x8007)
            result['about'] = snapshot(about)
            screenshot(about,output/'about.png')
            gui.PostMessage(about,win32con.WM_COMMAND,1,0)
            wait_for(lambda: not gui.IsWindow(about))
            result['locations'] = []
            for index,location in enumerate(LOCATIONS):
                options = app.dialog(0x8001)
                for control in [1022,1023,1026,1032]: app.set_check(options,control,False)
                for radio in range(9): app.set_check(options,1003+radio,radio==index)
                app.dismiss(options,save=True)
                config = read_ini(default/'config.ini')['Setting']
                # Changing location during an already-visible tip takes effect
                # only on its next appearance in the original executable.
                wait_for(lambda: not gui.IsWindowVisible(app.main),timeout=4)
                gui.SendMessage(app.main,0x8005,0,0)
                wait_for(lambda: gui.IsWindowVisible(app.main) and alpha(app.main)==180)
                result['locations'].append(dict(location=config['locate'],window=list(gui.GetWindowRect(app.main))))
                assert config['locate'] == location
                sw,sh = win32api.GetSystemMetrics(0),win32api.GetSystemMetrics(1)
                expected = [(10,10),(sw//2-60,10),(sw-130,10),(10,sh//2-60),
                            (sw//2-60,sh//2-60),(sw-130,sh//2-60),(20,sh-159),
                            (sw//2-60,sh-159),(sw-130,sh-159)][index]
                assert gui.GetWindowRect(app.main)[:2] == expected
            # Both checkbox states persist; Auto Start is tested without creating a login link.
            result['switches'] = []
            for checked in [False,True]:
                options = app.dialog(0x8001)
                for control in CHECKS:
                    app.set_check(options,control,checked if control not in [1021,1023,1032] else False)
                app.dismiss(options,save=True)
                options = app.dialog(0x8001)
                result['switches'].append({str(control):gui.SendMessage(gui.GetDlgItem(options,control),0xf0,0,0) for control in CHECKS})
                app.dismiss(options)
            app.close(); app = None

            custom = root/'custom'; custom.mkdir()
            ini = '[Setting]\nLanguage=1\nAutoStart=0\nSound=0\nCustom=0\nScrollkey=0\n'
            ini += '[Tips]\n' + ''.join(f'{i}=提示{i}\n' for i in range(21))
            ini += '[Menu]\n' + ''.join(f'{i}=菜单{i}\n' for i in range(12))
            ini += 'About=关于测试\nOption=选项测试\nExit=退出测试\nTitle=标题测试\nCtrlKey=控制键\n'
            app = App(executable,custom).start(ini,skin=True)
            result['localized_menu'] = app.menu()
            options = app.dialog(0x8001)
            result['localized_options'] = snapshot(options)
            result['localized_tooltips'] = app.tooltips(options)
            screenshot(options,output/'localized-options.png')
            assert gui.IsWindowVisible(gui.GetDlgItem(options,1021))
            app.dismiss(options)
            about = app.dialog(0x8007)
            result['localized_about'] = snapshot(about)
            gui.PostMessage(about,win32con.WM_COMMAND,1,0)
            wait_for(lambda: not gui.IsWindow(about))

            # White backdrop makes semi-transparent notification pixels comparable.
            x,y = gui.GetWindowRect(app.main)[:2]
            backdrop = gui.CreateWindowEx(0x08000080,'STATIC','',0x80000006,
                                          x-2,y-2,126,128,0,0,0,None)
            gui.SetWindowPos(backdrop,-1,x-2,y-2,126,128,0x50)
            result['lock_notifications'] = []
            for key,name in [(0x14,'caps'),(0x90,'num'),(0x91,'scroll')]:
                for index in range(2):
                    toggle(key)
                    wait_for(lambda: gui.IsWindowVisible(app.main) and alpha(app.main)==180)
                    sample = dict(key=name,on=lock_state(key),alpha=alpha(app.main),size=list(gui.GetClientRect(app.main)))
                    file = output/f'{name}-{int(sample["on"])}.png'
                    ImageGrab.grab(bbox=gui.GetWindowRect(app.main)).save(file)
                    result['lock_notifications'].append(sample)
            wait_for(lambda: not gui.IsWindowVisible(app.main),timeout=4)
            result['notification_fades_out'] = True
            # Double tap the selected control key, even with Screen Tips disabled.
            options = app.dialog(0x8001)
            app.set_check(options,1024,False)
            app.dismiss(options,save=True)
            for _ in range(2):
                win32api.keybd_event(0xa2,0,0,0)
                win32api.keybd_event(0xa2,0,win32con.KEYEVENTF_KEYUP,0)
                time.sleep(.045)
            wait_for(lambda: gui.IsWindowVisible(app.main) and alpha(app.main)==180)
            result['ctrl_without_screen_tips'] = True
            ImageGrab.grab(bbox=gui.GetWindowRect(app.main)).save(output/'ctrl-summary.png')
            app.close(); app = None

            # Skin-only mode is supported. The final skin slot aliases Menu/0.
            skins = root/'skins'; skins.mkdir()
            app = App(executable,skins).start('[Setting]\nAutoStart=0\nSound=0\nCustom=1\nLanguage=0\n',skin=True)
            options = app.dialog(0x8001)
            result['skin_options'] = snapshot(options)
            assert gui.IsWindowVisible(gui.GetDlgItem(options,1021))
            assert gui.SendMessage(gui.GetDlgItem(options,1021),0xf0,0,0)==1
            app.dismiss(options)
            app.close(); app = None

            # Preserve and explicitly verify the existing combination failure.
            broken = root/'existing-fault'; broken.mkdir()
            app = App(executable,broken).start('[Setting]\nAutoStart=0\nSound=0\nCustom=1\nLanguage=1\n',skin=True)
            app.expected_exit = 0xc0000005
            gui.PostMessage(app.main,win32con.WM_COMMAND,0x8001,0)
            wait_for(lambda: app.process.poll() is not None,timeout=6)
            result['existing_skin_language_fault'] = app.process.returncode
            assert result['existing_skin_language_fault']==0xc0000005
            app.close(); app = None
    finally:
        if app: app.close()
        if backdrop and gui.IsWindow(backdrop): gui.DestroyWindow(backdrop)
        for key,value in saved_locks.items():
            if lock_state(key) != value: toggle(key)
        win32api.SetCursorPos(cursor)
    (output/'results.json').write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf-8')
    print('PASS: 55 native resources; default/localized dialogs and menus; 21 tooltips; Cancel; 9 actual positions; settings persistence; 6 lock transitions; fade; Ctrl summary; skin mode; existing skin/language fault 0xC0000005; clean exit.')
    return result


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exe',type=Path,required=True)
    ap.add_argument('--output',type=Path,required=True)
    args = ap.parse_args()
    run(args.exe.resolve(),args.output.resolve())


if __name__ == '__main__':
    main()
