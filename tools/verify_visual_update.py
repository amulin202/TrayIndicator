"""Check version resources, bottom-right default, app picker and reference tray artwork."""
import argparse
import ctypes as c
from ctypes import wintypes as w
from contextlib import ExitStack
from pathlib import Path
import struct
import tempfile
import time
import sys
import frida
import pefile
import win32api
import win32con
import win32gui as gui
from PIL import ImageGrab
from verify import App,wait_for,kernel,read_ini,lock_state,toggle
from verify_extended import open_advanced,page,dismiss,dialogs,has_control
from verify_keys_privacy import Fixture
from probe_runtime import icon_hash,user
from test_desktop_state import preserve_startup,preserve_numlock

HOOK=r'''
let light=1,dpi=96,caseId=0;
const n=Process.pointerSize===8?{id:16,icon:32,tip:40}:{id:8,icon:20,tip:24};
Interceptor.attach(Process.getModuleByName('advapi32.dll').getExportByName('RegGetValueW'),{
 onEnter(args){this.theme=!args[2].isNull()&&args[2].readUtf16String()==='SystemUsesLightTheme';this.data=args[5];},
 onLeave(ret){if(this.theme&&!this.data.isNull()){this.data.writeU32(light);ret.replace(0);}}
});
Interceptor.attach(Process.getModuleByName('user32.dll').getExportByName('GetDpiForWindow'),{onLeave(ret){ret.replace(dpi);}});
Interceptor.attach(Process.getModuleByName('shell32.dll').getExportByName('Shell_NotifyIconW'),{
 onEnter(args){const p=args[1],id=p.add(n.id).readU32();if(id>=3&&id<=5&&args[0].toInt32()!==2)send({id,icon:p.add(n.icon).readPointer().toUInt32(),tip:p.add(n.tip).readUtf16String(),caseId});}
});
rpc.exports={variant(value,scale){light=value;dpi=scale;return ++caseId;}};
'''


def list_text(app,view,index,column):
    remote=kernel.VirtualAllocEx(app.handle,None,2048,0x3000,4);assert remote
    try:
        data=bytearray(80);struct.pack_into('<i',data,8,column)
        struct.pack_into('<Q' if app.pointer_size==8 else '<I',data,24 if app.pointer_size==8 else 20,remote+128)
        struct.pack_into('<i',data,32 if app.pointer_size==8 else 24,900);raw=bytes(data);written=c.c_size_t()
        assert kernel.WriteProcessMemory(app.handle,c.c_void_p(remote),raw,len(raw),c.byref(written))
        gui.SendMessage(view,0x1073,index,remote);return app.read(remote+128,1800).decode('utf-16le').split('\0')[0]
    finally:kernel.VirtualFreeEx(app.handle,c.c_void_p(remote),0,0x8000)


def select_row(app,view,index):
    remote=kernel.VirtualAllocEx(app.handle,None,64,0x3000,4);assert remote
    try:
        raw=struct.pack('<5I',0,0,0,0x2000,0xf000);written=c.c_size_t()
        assert kernel.WriteProcessMemory(app.handle,c.c_void_p(remote),raw,len(raw),c.byref(written));assert gui.SendMessage(view,0x102b,index,remote)
    finally:kernel.VirtualFreeEx(app.handle,c.c_void_p(remote),0,0x8000)


@preserve_startup
@preserve_numlock
def run(executable,output):
    output.mkdir(parents=True,exist_ok=True);app=None;session=None;fixture=None
    saved={key:lock_state(key) for key in (0x14,0x90,0x91)}
    try:
        pe=pefile.PE(str(executable));fixed=pe.VS_FIXEDFILEINFO[0]
        assert (fixed.FileVersionMS,fixed.FileVersionLS,fixed.ProductVersionMS,fixed.ProductVersionLS)==(0x10000,0,0x10000,0)
        fixed_offset=fixed.get_file_offset();pe.close()
        with tempfile.TemporaryDirectory(prefix='TrayIndicator-visual-') as directory,ExitStack() as cleanup:
            cleanup.callback(lambda:app.close() if app else None)
            folder=Path(directory);app=App(executable,folder).start();basic,settings=open_advanced(app)
            assert gui.SendMessage(gui.GetDlgItem(basic,1011),0xf0,0,0)==1
            dismiss(settings);gui.SendMessage(app.main,0x8005,0,0);wait_for(lambda:gui.IsWindowVisible(app.main))
            rectangle=gui.GetWindowRect(app.main);work=win32api.GetMonitorInfo(win32api.MonitorFromWindow(app.main))['Work']
            assert rectangle[0]>(work[0]+work[2])/2 and rectangle[1]>(work[1]+work[3])/2
            gui.SendMessage(app.main,0x8006,0,0)
            about=app.dialog(0x8007);assert gui.GetWindowText(gui.GetDlgItem(about,1046)).endswith('1.0.0.0')
            assert gui.SendMessage(gui.GetDlgItem(about,1044),0x171,0,0);references=gui.GetWindowText(gui.GetDlgItem(about,1042)).splitlines();assert len(references)==6
            gui.RedrawWindow(about,None,None,0x185);time.sleep(.1);ImageGrab.grab(bbox=gui.GetWindowRect(about)).save(output/'about.png');dismiss(about,True)
            fixture=Fixture('TrayIndicator process picker fixture');basic,settings=open_advanced(app);page(app,settings,5)
            view=gui.GetDlgItem(settings,1324);assert gui.GetClassName(view)=='SysListView32'
            count=gui.SendMessage(view,0x1004,0,0);processes=[list_text(app,view,i,1).lower() for i in range(count)]
            assert not set(processes)&{'svchost.exe','services.exe','lsass.exe','dwm.exe','trayindicator.exe'},processes
            target=Path(sys.executable).name.lower();assert target in processes,processes;select_row(app,view,processes.index(target))
            gui.SendMessage(settings,0x111,3,0);assert gui.IsWindow(settings)
            config=read_ini(folder/'config.ini')['Setting'];assert config['bossprocesscount']=='1' and Path(config['bossprocess0']).name.lower()==target
            gui.RedrawWindow(settings,None,None,0x185);time.sleep(.1);ImageGrab.grab(bbox=gui.GetWindowRect(settings)).save(output/'app-picker.png')
            fixture.close();fixture=None;gui.SendMessage(settings,0x111,1326,0);gui.SendMessage(settings,0x111,3,0)
            assert read_ini(folder/'config.ini')['Setting']['bossprocess0']==config['bossprocess0']
            dismiss(settings);app.close();app=None
            # An isolated copy with changed VERSIONINFO must change About without recompilation.
            changed=bytearray(executable.read_bytes());struct.pack_into('<II',changed,fixed_offset+8,0x00090008,0x00070006)
            staged=folder/'version-probe.exe';staged.write_bytes(changed);version_dir=folder/'version';version_dir.mkdir();app=App(staged,version_dir).start()
            about=app.dialog(0x8007);assert gui.GetWindowText(gui.GetDlgItem(about,1046)).endswith('9.8.7.6');dismiss(about,True);app.close();app=None
            print('PASS: bottom-right default; native file/product version 1.0.0.0; About icon and separate reference lines; About reads changed VERSIONINFO; user-app process picker and saved selection.',flush=True)
            app=App(executable,folder).start('[Setting]\nAutoStart=0\nSound=0\nDisplay=0\nControl=0\nIndependentTray=1\nUiLanguage=en-US\n')
            session=frida.attach(app.process.pid);script=session.create_script(HOOK);events=[]
            script.on('message',lambda message,data:events.append(message['payload']) if message['type']=='send' else (_ for _ in ()).throw(AssertionError(message)))
            script.load();art=Path(__file__).resolve().parents[1]/'assets/caplocknumlock'
            for light in (0,1):
                for dpi in (96,144,192):
                    for state in (False,True):
                        for key in saved:
                            if lock_state(key)!=state:toggle(key)
                        case=script.exports_sync.variant(light,dpi);gui.SendMessage(app.main,0x218,0x12,0);time.sleep(.4)
                        wait_for(lambda:len({e['id'] for e in events if e['caseId']==case})==3)
                        icons={e['id']:e['icon'] for e in events if e['caseId']==case}
                        for index,key in enumerate(('CapsLock','NumLock','ScrollLock')):
                            name=key+('On' if state else 'Off_Light' if light else 'Off')+'.ico'
                            expected=user.LoadImageW(None,str(art/name),1,dpi//6,dpi//6,0x10);assert expected
                            try:assert icon_hash(icons[index+3],0xffffff if light else 0x202020)==icon_hash(expected,0xffffff if light else 0x202020),(name,dpi)
                            finally:user.DestroyIcon(expected)
            print('PASS: actual tray icons match all CaplockNumlock reference states in both themes at 100/150/200% DPI.',flush=True)
            session.detach();session=None
    finally:
        if session:session.detach()
        if app:app.close()
        if fixture:fixture.close()
        for key,value in saved.items():
            if lock_state(key)!=value:toggle(key)


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--exe',type=Path,required=True);parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args();run(args.exe.resolve(),args.output.resolve())
