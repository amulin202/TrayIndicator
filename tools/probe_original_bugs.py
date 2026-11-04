"""Bounded bug reproduction against an isolated copy of the supplied executable."""
import argparse
from contextlib import ExitStack
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
from pathlib import Path
import tempfile
import time

import frida
import win32api
import win32con
import win32gui as gui
from PIL import ImageGrab,ImageChops

from verify import App,alpha,lock_state,toggle,wait_for,read_ini
from probe_runtime import icon_hash,expected_icon

user=c.WinDLL('user32',use_last_error=True)
user.GetGuiResources.argtypes=[w.HANDLE,w.DWORD]
user.GetGuiResources.restype=w.DWORD


def run(executable,output):
    output.mkdir(parents=True,exist_ok=True)
    result={'executable_sha256':hashlib.sha256(executable.read_bytes()).hexdigest()}
    app,session=None,None
    saved_num=lock_state(0x90)
    saved_cursor=gui.GetCursorPos()
    with tempfile.TemporaryDirectory(prefix='KeyboardIndicator-bugs-') as temp,ExitStack() as cleanup:
        root=Path(temp)
        def stop():
            nonlocal app,session
            if session:
                session.detach();session=None
            if app:
                app.close();app=None
        cleanup.callback(stop)
        try:
            def start(name,ini):
                nonlocal app
                stop()
                folder=root/name;folder.mkdir()
                app=App(executable,folder).start(ini)
                return app

            start('gdi','[Setting]\nAutoStart=0\nSound=0\nDisplay=1\nControl=1\n')
            wait_for(lambda:alpha(app.main)==180)
            before=user.GetGuiResources(app.handle,0)
            for _ in range(100):gui.SendMessage(app.main,0x8005,0,0)
            time.sleep(.05)
            after=user.GetGuiResources(app.handle,0)
            result['gdi_repeated_notifications']={'notifications':100,'before':before,'after':after,'growth':after-before}
            print('GDI',result['gdi_repeated_notifications'],flush=True)

            start('fade','[Setting]\nAutoStart=0\nSound=0\nDisplay=1\nControl=1\n')
            wait_for(lambda:alpha(app.main)==180)
            mid=wait_for(lambda:alpha(app.main) if alpha(app.main) is not None and 0<alpha(app.main)<=90 else None,timeout=4)
            gui.SendMessage(app.main,0x8005,0,0)
            time.sleep(.4)
            after=alpha(app.main)
            rebound=wait_for(lambda:alpha(app.main) if gui.IsWindowVisible(app.main) and alpha(app.main)>mid else None,timeout=3)
            result['new_notification_during_fade']={'alpha_when_retriggered':mid,'alpha_after_400ms':after,'later_alpha_rebound':rebound}
            print('FADE',result['new_notification_during_fade'],flush=True)

            start('paint','[Setting]\nAutoStart=0\nSound=0\nDisplay=1\nControl=1\n')
            wait_for(lambda:alpha(app.main)==180)
            rect=gui.GetWindowRect(app.main)
            before=ImageGrab.grab(bbox=rect)
            gui.InvalidateRect(app.main,None,True)
            gui.UpdateWindow(app.main)
            time.sleep(.08)
            after=ImageGrab.grab(bbox=rect)
            before.save(output/'paint-before.png');after.save(output/'paint-after.png')
            diff=ImageChops.difference(before.crop((10,10,110,110)).convert('RGB'),after.crop((10,10,110,110)).convert('RGB'))
            changed=sum(max(pixel)>20 for pixel in diff.get_flattened_data())
            result['paint_invalidation']={'central_pixels_changed_over_20':changed,'alpha_after':alpha(app.main),'visible_after':bool(gui.IsWindowVisible(app.main))}
            print('PAINT',result['paint_invalidation'],flush=True)

            stop()
            folder=root/'config-exe';folder.mkdir()
            working=root/'config-cwd';working.mkdir()
            (folder/'config.ini').write_text('[Setting]\nAutoStart=0\nSound=1\n',encoding='utf-16')
            app=App(executable,folder)
            # Keep the executable in folder A but launch it with working folder B.
            app.folder=working
            app.start()
            options=app.dialog(0x8001)
            app.set_check(options,1022,False)
            app.set_check(options,1023,False)
            app.dismiss(options,save=True)
            stored_a=read_ini(folder/'config.ini')['Setting']['sound']
            stored_b=read_ini(working/'config.ini')['Setting']['sound']
            stop()
            app=App(executable,folder);app.folder=working;app.start()
            options=app.dialog(0x8001)
            reread=gui.SendMessage(gui.GetDlgItem(options,1022),win32con.BM_GETCHECK,0,0)
            app.dismiss(options)
            result['configuration_directory_mismatch']={'exe_directory_sound':stored_a,'working_directory_sound':stored_b,'sound_after_restart':reread}
            print('CONFIG',result['configuration_directory_mismatch'],flush=True)

            start('repeat','[Setting]\nAutoStart=0\nSound=0\nDisplay=0\nControl=0\nVolume=0\n')
            events=[]
            session=frida.attach(app.process.pid)
            script=session.create_script("Interceptor.attach(Process.getModuleByName('shell32.dll').getExportByName('Shell_NotifyIconW'),{onEnter(args){if(args[0].toUInt32()===1)send({icon:args[1].add(20).readU32()});}});")
            script.on('message',lambda msg,data:events.append(msg['payload']) if msg['type']=='send' else None)
            script.load()
            icon_masks={expected_icon(120+mask):mask for mask in range(8)}
            samples=[]
            try:
                for i in range(3):
                    count=len(events)
                    win32api.keybd_event(0x90,0,0,0)
                    wait_for(lambda:len(events)>count)
                    time.sleep(.04)
                    actual=(4 if lock_state(0x90) else 0)|(2 if lock_state(0x14) else 0)|(1 if lock_state(0x91) else 0)
                    shown=icon_masks[icon_hash(events[-1]['icon'])]
                    samples.append({'keydown_number':i+1,'actual_system_mask':actual,'displayed_tray_mask':shown,'match':actual==shown})
            finally:
                win32api.keybd_event(0x90,0,win32con.KEYEVENTF_KEYUP,0)
            result['repeated_numlock_keydown']=samples
            print('REPEAT',samples,flush=True)
        finally:
            stop()
            if lock_state(0x90)!=saved_num:toggle(0x90)
            win32api.SetCursorPos(saved_cursor)
    (output/'results.json').write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf-8')
    print('DONE: bounded original-only checks; process, Num Lock and cursor restored.',flush=True)
    return result


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--exe',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    run(args.exe.resolve(),args.output.resolve())
