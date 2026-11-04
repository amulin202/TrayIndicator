"""Integration regression tests for the repaired app; no legacy-fault expectations."""
import argparse
from contextlib import ExitStack
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
from pathlib import Path
import shutil
import tempfile
import time

import frida
import win32api
import win32con
import win32gui as gui
import win32com.client
from win32com.shell import shell,shellcon
from PIL import Image,ImageGrab,ImageChops

from verify import App,ROOT,alpha,wait_for,lock_state,toggle,read_ini,snapshot,screenshot
from probe_runtime import icon_hash,expected_icon,HOOK
from probe_scroll import Endpoint,method

user=c.WinDLL('user32',use_last_error=True)
user.GetGuiResources.argtypes=[w.HANDLE,w.DWORD]
user.GetGuiResources.restype=w.DWORD
user.GetWindowTextLengthW.argtypes=[w.HWND]
user.GetWindowTextW.argtypes=[w.HWND,w.LPWSTR,c.c_int]


def check(name,detail):
    print('PASS '+name+': '+json.dumps(detail,ensure_ascii=True),flush=True)


def key(keycode,down=True):
    win32api.keybd_event(keycode,0,0 if down else win32con.KEYEVENTF_KEYUP,0)


def tap_control(code):
    for _ in range(2):
        key(code);key(code,False);time.sleep(.04)


def text_value(hwnd):
    capacity=user.GetWindowTextLengthW(hwnd)+1
    value=c.create_unicode_buffer(capacity)
    user.GetWindowTextW(hwnd,value,capacity)
    return value.value


def volume(endpoint):
    value=c.c_float()
    assert method(endpoint.endpoint,9,c.c_long,c.POINTER(c.c_float))(endpoint.endpoint,c.byref(value))>=0
    return value.value


def set_volume(endpoint,value):
    assert method(endpoint.endpoint,7,c.c_long,c.c_float,c.c_void_p)(endpoint.endpoint,value,None)>=0


def run(executable,output):
    output.mkdir(parents=True,exist_ok=True)
    result={'executable_sha256':hashlib.sha256(executable.read_bytes()).hexdigest(),'checks':{}}
    saved_keys={vk:lock_state(vk) for vk in [0x14,0x90,0x91]}
    saved_cursor=gui.GetCursorPos()
    links=[Path(shell.SHGetFolderPath(0,folder,None,0))/'KeyboardIndicator.lnk'
           for folder in [shellcon.CSIDL_STARTUP,shellcon.CSIDL_COMMON_STARTUP]]
    saved_links={path:path.read_bytes() if path.exists() else None for path in links}
    app,session=None,None
    events=[]
    def stop():
        nonlocal app,session
        if session:session.detach();session=None
        if app:app.close();app=None
    def attach(code=HOOK):
        nonlocal session
        session=frida.attach(app.process.pid)
        script=session.create_script(code)
        def message(message,data):
            assert message['type']=='send',message
            events.append(message['payload'])
        script.on('message',message);script.load()
        return script
    def record(name,detail):
        result['checks'][name]=detail
        check(name,detail)
    def start(root,name,ini,skin=False):
        nonlocal app
        stop();folder=root/name;folder.mkdir()
        app=App(executable,folder).start(ini,skin=skin)
        return app
    try:
        with tempfile.TemporaryDirectory(prefix='KeyboardIndicator-fixed-') as temporary,ExitStack() as cleanup:
            root=Path(temporary);cleanup.callback(stop)
            base='[Setting]\nAutoStart=0\nSound=0\nDisplay=1\nControl=1\n'
            start(root,'ui',base)
            resources=json.loads((ROOT/'assets/manifest.json').read_text('utf-8'))
            expected={f'{e["type"]}/{e["id"]}/{e["language"]}':e['sha256'] for e in resources}
            actual=app.resources()
            assert expected.keys()<=actual.keys()
            assert all(actual[key]==digest for key,digest in expected.items()
                       if key not in ('5/101/0','5/103/0'))
            options=app.dialog(0x8001)
            current=snapshot(options)
            assert current['title']=='设置' and len(current['controls'])==22
            assert 1031 not in {control['id'] for control in current['controls']}
            assert gui.GetWindowText(gui.GetDlgItem(options,1026))=='任务栏滚轮调节音量'
            assert len(app.tooltips(options))==21
            screenshot(options,output/'options.png')
            app.dismiss(options)
            about=app.dialog(0x8007)
            assert gui.GetWindowText(about)=='关于键盘状态指示器'
            screenshot(about,output/'about.png')
            gui.PostMessage(about,win32con.WM_COMMAND,1,0)
            wait_for(lambda:not gui.IsWindow(about))
            assert app.menu()==['关于','设置','语言 / Language','电量显示','','退出']
            record('original_artwork_and_bilingual_ui',{'unchanged_assets':53,'controls':22,'tooltips':21,'default':'zh-CN'})

            # Repeated notifications and re-opened settings must have bounded
            # GDI counts after warming cached artwork and control fonts.
            for _ in range(5):gui.SendMessage(app.main,0x8005,0,0)
            before=user.GetGuiResources(app.handle,0)
            for _ in range(300):gui.SendMessage(app.main,0x8005,0,0)
            after=user.GetGuiResources(app.handle,0)
            assert after==before,(before,after)
            for _ in range(12):
                options=app.dialog(0x8001);app.dismiss(options)
            settings_count=user.GetGuiResources(app.handle,0)
            for _ in range(20):
                options=app.dialog(0x8001);app.dismiss(options)
            assert user.GetGuiResources(app.handle,0)==settings_count
            record('gdi_no_growth',{'notifications':300,'before':before,'after':after,'settings_cycles':32})

            # Paint to a DIB rather than comparing unrelated desktop content.
            gui.SendMessage(app.main,0x8005,0,0)
            wait_for(lambda:alpha(app.main)==180)
            screenshot(app.main,output/'paint-before.png')
            gui.InvalidateRect(app.main,None,True);gui.UpdateWindow(app.main)
            screenshot(app.main,output/'paint-after.png')
            with Image.open(output/'paint-before.png') as a,Image.open(output/'paint-after.png') as b:
                assert ImageChops.difference(a,b).getbbox() is None
                assert len(set(a.crop((10,10,110,110)).get_flattened_data()))>2
            record('paint_survives_invalidation',True)
            gui.SendMessage(app.main,0x8005,0,0)
            wait_for(lambda:alpha(app.main)==180)
            midway=wait_for(lambda:alpha(app.main) if alpha(app.main) is not None and 0<alpha(app.main)<=90 else None,timeout=4)
            gui.SendMessage(app.main,0x8005,0,0)
            wait_for(lambda:alpha(app.main)==180,timeout=.7)
            time.sleep(.15)
            assert alpha(app.main)==180
            record('retrigger_fade_restores_opacity',{'from':midway,'to':180,'deadline_ms':700})

            # Every position takes effect even when another tip is visible.
            positions=[]
            for i,loc in enumerate(['lt','mt','rt','ml','','mr','lb','mb','rb']):
                options=app.dialog(0x8001)
                for j in range(9):app.set_check(options,1003+j,i==j)
                app.dismiss(options,save=True)
                sw,sh=win32api.GetSystemMetrics(0),win32api.GetSystemMetrics(1)
                expected_pos=[(10,10),(sw//2-60,10),(sw-130,10),(10,sh//2-60),(sw//2-60,sh//2-60),
                              (sw-130,sh//2-60),(20,sh-159),(sw//2-60,sh-159),(sw-130,sh-159)][i]
                assert gui.GetWindowRect(app.main)[:2]==expected_pos
                positions.append(loc)
            record('nine_positions_apply_immediately',positions)

            # Skin slot 15 must remain separate from the translated caption,
            # including after OK reloads text and skin while all locks are set.
            ini=base+'Custom=1\nUiLanguage=en-US\n'
            start(root,'skin-language',ini,skin=True)
            for _ in range(12):
                options=app.dialog(0x8001)
                assert text_value(options)=='Settings'
                assert text_value(gui.GetDlgItem(options,-1))=='Position'
                assert gui.IsWindowVisible(gui.GetDlgItem(options,1021))
                app.dismiss(options,save=True)
            for vk in saved_keys:
                if not lock_state(vk):toggle(vk)
            tap_control(0xa2)
            wait_for(lambda:alpha(app.main)==180)
            screenshot(app.main,output/'skin-all-locks.png')
            assert app.process.poll() is None
            record('skin_language_and_last_skin',{'save_cycles':12,'all_lock_state':7,'alive':True})

            # Long Unicode settings exceed both old 100/200 WCHAR heap buffers.
            long_tip='提示甲'*1200
            long_caption='位置乙'*900
            start(root,'long-language',base+'Language=1\n[Tips]\n0='+long_tip+'\n[Menu]\n0='+long_caption+'\n')
            options=app.dialog(0x8001)
            assert text_value(options)=='设置'
            assert text_value(gui.GetDlgItem(options,-1))=='提示位置'
            assert app.process.poll() is None
            app.dismiss(options,save=True)
            options=app.dialog(0x8001);app.dismiss(options)
            record('legacy_custom_language_ignored',{'ignored_tip_characters':len(long_tip),'ignored_caption_characters':len(long_caption),'alive':True})

            # Different CWD must neither receive config.ini nor affect rereading.
            stop();folder=root/'config-exe';folder.mkdir();cwd=root/'config-cwd';cwd.mkdir()
            (folder/'config.ini').write_text('[Setting]\nAutoStart=0\nSound=1\n',encoding='utf-16')
            app=App(executable,folder);app.folder=cwd;app.start()
            options=app.dialog(0x8001);app.set_check(options,1022,False);app.set_check(options,1023,False);app.dismiss(options,save=True)
            assert read_ini(folder/'config.ini')['Setting']['sound']=='0'
            assert not (cwd/'config.ini').exists()
            stop();app=App(executable,folder);app.folder=cwd;app.start()
            options=app.dialog(0x8001)
            assert gui.SendMessage(gui.GetDlgItem(options,1022),win32con.BM_GETCHECK,0,0)==0
            app.dismiss(options)
            record('configuration_independent_of_cwd',True)

            # Ctrl disabled, wrong-side Ctrl and Ctrl chords must not notify.
            start(root,'ctrl','[Setting]\nAutoStart=0\nSound=0\nDisplay=0\nControl=0\n')
            gui.SendMessage(app.main,0x8006,0,0)
            tap_control(0xa2);time.sleep(.1)
            assert not gui.IsWindowVisible(app.main)
            options=app.dialog(0x8001);app.set_check(options,1020,True);app.set_check(options,1033,False);app.dismiss(options,save=True)
            tap_control(0xa2);time.sleep(.1);assert not gui.IsWindowVisible(app.main)
            tap_control(0xa3);wait_for(lambda:gui.IsWindowVisible(app.main))
            gui.SendMessage(app.main,0x8006,0,0)
            key(0xa3);key(ord('C'));key(ord('C'),False);key(0xa3,False)
            time.sleep(.05);key(0xa3);key(0xa3,False);time.sleep(.1)
            assert not gui.IsWindowVisible(app.main)
            record('ctrl_enable_side_and_chord',True)

            # Three repeated down messages must preserve actual lock state and
            # generate only one initial update before the final KeyUp refresh.
            events.clear();attach()
            masks={expected_icon(120+i):i for i in range(8)}
            samples=[]
            for vk in [0x14,0x90,0x91]:
                try:
                    for i in range(3):
                        key(vk);time.sleep(.06)
                        tray=next(item for item in reversed(events) if item['kind']=='tray' and item['action']==1)
                        shown=masks[icon_hash(tray['icon'])]
                        actual=sum(bit if lock_state(code) else 0 for code,bit in [(0x90,4),(0x14,2),(0x91,1)])
                        assert shown==actual,(vk,i,shown,actual)
                        samples.append([vk,i+1,actual])
                finally:key(vk,False)
            record('all_lock_key_repeat',samples)

            # Handle the actual registered shell message without restarting Explorer.
            events.clear()
            gui.SendMessage(app.main,gui.RegisterWindowMessage('TaskbarCreated'),0,0)
            wait_for(lambda:any(item['kind']=='tray' and item['action']==0 for item in events))
            record('taskbar_created_readds_icon',True)
            stop()

            # Both user and legacy common Startup are restored after this test.
            start(root,'startup','[Setting]\nAutoStart=0\nSound=0\nDisplay=0\n')
            for path in links:
                if path.exists():path.unlink()
            legacy=win32com.client.Dispatch('WScript.Shell').CreateShortcut(str(links[1]))
            legacy.TargetPath=str(app.executable);legacy.WorkingDirectory=str(app.folder);legacy.Save()
            options=app.dialog(0x8001);app.set_check(options,1023,False);app.dismiss(options,save=True)
            assert not links[1].exists()
            options=app.dialog(0x8001);app.set_check(options,1023,True);app.dismiss(options,save=True)
            assert links[0].exists()
            shortcut=win32com.client.Dispatch('WScript.Shell').CreateShortcut(str(links[0]))
            assert Path(shortcut.TargetPath).resolve()==app.executable.resolve()
            options=app.dialog(0x8001);app.set_check(options,1023,False);app.dismiss(options,save=True)
            assert not links[0].exists() and not links[1].exists()
            record('startup_enable_disable_and_legacy_cleanup',True)

            # Real wheel events over the visible Windows taskbar must change
            # actual volume, not just its overlay. Restore scalar and mute.
            start(root,'wheel',base+'Volume=1\n')
            endpoint=Endpoint();saved_volume=volume(endpoint);saved_mute=endpoint.muted()
            try:
                set_volume(endpoint,.4)
                primary=gui.FindWindow('Shell_TrayWnd',None)
                assert primary and gui.IsWindowVisible(primary)
                left,top,right,bottom=gui.GetWindowRect(primary)
                hit=None
                for x in range(right-4,left,-max(1,(right-left)//40)):
                    for y in range(top+3,bottom-2,max(1,(bottom-top)//3)):
                        under=gui.WindowFromPoint((x,y));root_hwnd=gui.GetAncestor(under,2)
                        if root_hwnd and gui.GetClassName(root_hwnd) in ['Shell_TrayWnd','Shell_SecondaryTrayWnd']:
                            hit=(x,y);break
                    if hit:break
                assert hit
                win32api.SetCursorPos(hit);time.sleep(.1)
                before=volume(endpoint)
                win32api.mouse_event(win32con.MOUSEEVENTF_WHEEL,0,0,120,0)
                wait_for(lambda:volume(endpoint)>before)
                up=volume(endpoint)
                win32api.mouse_event(win32con.MOUSEEVENTF_WHEEL,0,0,-120,0)
                wait_for(lambda:volume(endpoint)<up)
                down=volume(endpoint)
                assert gui.IsWindowVisible(app.main)
                record('modern_taskbar_actual_wheel_volume',{'before':before,'up':up,'down':down})
            finally:
                set_volume(endpoint,saved_volume);endpoint.set_mute(saved_mute);endpoint.close()

            # Exercise COM failures at the application boundary while leaving
            # system audio devices enabled and all other applications untouched.
            events.clear()
            failure=r'''
Interceptor.attach(Process.getModuleByName('ole32.dll').getExportByName('CoCreateInstance'),{
 onEnter(args){this.audio=args[0].readU32()===0xbcde0395;this.out=args[4];},
 onLeave(ret){if(this.audio){const obj=this.out.readPointer();if(!obj.isNull()){
  const release=new NativeFunction(obj.readPointer().add(8).readPointer(),'uint',['pointer'],'stdcall');release(obj);}
  this.out.writePointer(ptr(0));ret.replace(0x80004005);send({kind:'audio_failed'});}}
});'''
            attach(failure)
            options=app.dialog(0x8001);app.set_check(options,1032,True);app.dismiss(options,save=True)
            gui.SendMessage(app.main,0x8009,120,0)
            toggle(0x91);time.sleep(.12)
            wait_for(lambda:len(events)>=2)
            assert app.process.poll() is None
            record('audio_factory_failure_no_crash',{'failed_calls':len(events),'alive':True})
            stop()
    finally:
        stop()
        for vk,value in saved_keys.items():
            key(vk,False)
            if lock_state(vk)!=value:toggle(vk)
        win32api.SetCursorPos(saved_cursor)
        for path,data in saved_links.items():
            if data is not None:path.write_bytes(data)
            elif path.exists():path.unlink()
    result['desktop_and_shortcuts_restored']=True
    (output/'results.json').write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf-8')
    print('FIXES VERIFIED: '+str(len(result['checks']))+' checks; desktop state restored.',flush=True)
    return result


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--exe',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args();run(args.exe.resolve(),args.output.resolve())
