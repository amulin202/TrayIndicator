"""Num Lock and real tray-menu integration with controlled PnP battery data."""
import argparse
from contextlib import ExitStack
import ctypes as c
from ctypes import wintypes as w
import json
from pathlib import Path
import tempfile
import time

import frida
import win32gui as gui
import win32api
from PIL import ImageGrab

from verify import App,lock_state,toggle,wait_for,process_windows,read_ini,screenshot
from verify_languages import menu_text,assert_fit
from probe_runtime import icon_hash,expected_icon
from verify_extended import open_advanced,dismiss
from test_desktop_state import preserve_startup,preserve_numlock

user=c.WinDLL('user32',use_last_error=True)
user.GetSubMenu.argtypes=[w.HMENU,c.c_int];user.GetSubMenu.restype=w.HMENU
user.GetMenuItemID.argtypes=[w.HMENU,c.c_int];user.GetMenuItemID.restype=w.UINT
user.GetMenuState.argtypes=[w.HMENU,w.UINT,w.UINT];user.GetMenuState.restype=w.UINT
user.GetMenuItemRect.argtypes=[w.HWND,w.HMENU,w.UINT,c.POINTER(w.RECT)]

FIXTURE=r'''
const devices=new Map();let next=0;let levels=[63,88,-1,42,1];
const off=Process.pointerSize===8?{id:16,flags:20,icon:32,tip:40,title:820,info:304}:{id:8,flags:12,icon:20,tip:24,title:804,info:288};
const names=['Test wireless headset','Test wireless keyboard','Test wireless mouse','Malformed array battery','Boolean battery flag'];
const setup=Process.getModuleByName('setupapi.dll');
Interceptor.attach(setup.getExportByName('SetupDiGetDeviceInstanceIdW'),{
 onEnter(args){this.device=args[1];this.node=args[1].add(20).readU32();this.out=args[2];this.cap=args[3].toUInt32();},
 onLeave(ret){if(!devices.has(this.node)&&next<5)devices.set(this.node,next++);
  const index=devices.get(this.node);if(index===undefined)return;
  if(index===2)this.device.add(4).writeByteArray([0x6f,0xe9,0x36,0x4d,0x25,0xe3,0xce,0x11,0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18]);
  const value=index===2?'BTHENUM\\DEV_112233445566\\TEST':'USB\\VID_FFFE&PID_000'+index+'\\TEST';
  if(this.cap>value.length){this.out.writeUtf16String(value);ret.replace(1);}}
});
Interceptor.attach(setup.getExportByName('SetupDiGetDevicePropertyW'),{
 onEnter(args){this.index=devices.get(args[1].add(20).readU32());this.key=args[2].readU32();this.pid=args[2].add(16).readU32();
  this.type=args[3];this.out=args[4];this.cap=args[5].toUInt32();},
 onLeave(ret){if(this.index===undefined||this.out.isNull())return;
  if(this.key===0xa45c254e&&this.pid===4){ret.replace(0);return;}
  if(this.key===0x83da6326&&this.pid===15&&this.index===2&&this.cap>=4){this.out.writeU32(1);this.type.writeU32(7);ret.replace(1);}
  if(this.key===0x104ea319&&this.pid===2){if(levels[this.index]<0){ret.replace(0);return;}
   if(this.cap>=4){this.out.writeU32(levels[this.index]);this.type.writeU32(this.index===3?0x1007:this.index===4?0x11:7);ret.replace(1);}}
  if((this.key===0xa45c254e&&(this.pid===14||this.pid===2))||(this.key===0x540b947e&&this.pid===4)){
   if(this.cap>(names[this.index].length+1)*2){this.out.writeUtf16String(names[this.index]);this.type.writeU32(0x12);ret.replace(1);}}
  if(this.key===0x8c7ed206&&this.pid===2&&this.cap>=16){
   this.out.writeByteArray([this.index+1,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff,0]);
   this.type.writeU32(0x0d);ret.replace(1);}}
});

const config=Process.getModuleByName('cfgmgr32.dll');
Interceptor.attach(config.getExportByName('CM_Get_Device_IDW'),{
 onEnter(args){this.index=devices.get(args[0].toUInt32());this.out=args[1];this.cap=args[2].toUInt32();},
 onLeave(ret){if(this.index===undefined)return;const value='USB\\VID_FFFE&PID_000'+this.index+'\\TEST';if(this.cap>value.length){this.out.writeUtf16String(value);ret.replace(0);}}
});
Interceptor.attach(config.getExportByName('CM_Get_Parent'),{
 onEnter(args){this.fixture=devices.has(args[1].toUInt32());},onLeave(ret){if(this.fixture)ret.replace(13);}
});
Interceptor.attach(Process.getModuleByName('shell32.dll').getExportByName('Shell_NotifyIconW'),{
 onEnter(args){const p=args[1];this.p=p;this.flags=p.add(off.flags).readU32();
  send({kind:'tray',action:args[0].toUInt32(),id:p.add(off.id).readU32(),flags:this.flags,icon:p.add(off.icon).readPointer().toUInt32(),
   tip:p.add(off.tip).readUtf16String(),title:p.add(off.title).readUtf16String(),info:p.add(off.info).readUtf16String()});
  if(this.flags&0x10)p.add(off.flags).writeU32(0);},
 onLeave(ret){if(this.flags&0x10)this.p.add(off.flags).writeU32(this.flags);}
});
Interceptor.attach(Process.getModuleByName('user32.dll').getExportByName('PostMessageW'),{
 onEnter(args){if(args[1].toUInt32()===0x800b)send({kind:'scan_completed'});}
});
rpc.exports={setLevel(index,value){levels[index]=value;}};
'''


def popup(app,capture=None):
    gui.PostMessage(app.main,0x8000,1,0x204)
    hwnd=wait_for(lambda:next((h for h in process_windows(app.process.pid) if gui.GetClassName(h)=='#32768'),None))
    menu=gui.SendMessage(hwnd,0x1e1,0,0)
    root=[menu_text(menu,i) for i in range(gui.GetMenuItemCount(menu))]
    assert root[0] in ('关于','About'),root
    index=next(i for i,text in enumerate(root) if text in ('电量','Battery'))
    submenu=user.GetSubMenu(menu,index);assert submenu
    gui.SendMessage(app.main,0x117,submenu,index)
    if capture:
        rect=w.RECT();assert user.GetMenuItemRect(app.main,menu,index,c.byref(rect))
        win32api.SetCursorPos(((rect.left+rect.right)//2,(rect.top+rect.bottom)//2))
        wait_for(lambda:len([h for h in process_windows(app.process.pid) if gui.GetClassName(h)=='#32768' and gui.IsWindowVisible(h)])>=2)
        time.sleep(.35)
        rects=[gui.GetWindowRect(h) for h in process_windows(app.process.pid) if gui.GetClassName(h)=='#32768' and gui.IsWindowVisible(h)]
        bounds=(min(r[0] for r in rects),min(r[1] for r in rects),max(r[2] for r in rects),max(r[3] for r in rects))
        ImageGrab.grab(bbox=bounds).save(capture)
    rows=[]
    for i in range(gui.GetMenuItemCount(submenu)):
        rows.append(dict(id=user.GetMenuItemID(submenu,i),text=menu_text(submenu,i),
                         checked=bool(user.GetMenuState(submenu,i,0x400)&8)))
    gui.PostMessage(app.main,0x1f,0,0);wait_for(lambda:not gui.IsWindowVisible(hwnd))
    return rows


@preserve_startup
@preserve_numlock
def run(executable,output):
    output.mkdir(parents=True,exist_ok=True)
    result={}
    saved_cursor=gui.GetCursorPos()
    app,session=None,None
    def stop():
        nonlocal app,session
        if session:session.detach();session=None
        if app:app.close();app=None
    try:
        with tempfile.TemporaryDirectory(prefix='KeyboardIndicator-battery-') as temporary,ExitStack() as cleanup:
            cleanup.callback(stop);root=Path(temporary)
            if lock_state(0x90):toggle(0x90)
            folder=root/'startup';folder.mkdir()
            app=App(executable,folder).start('[Setting]\nAutoStart=0\nSound=0\nDisplay=0\nControl=0\nNumLockOnStartup=1\n')
            wait_for(lambda:lock_state(0x90))
            toggle(0x90);time.sleep(.2);assert not lock_state(0x90)
            toggle(0x90)
            dialog,settings_window=open_advanced(app)
            assert gui.GetWindowText(gui.GetDlgItem(dialog,1034))=='启动时开启 Num Lock'
            assert_fit(dialog);screenshot(dialog,output/'settings-numlock.png')
            app.set_check(dialog,1034,False);dismiss(settings_window,True)
            assert lock_state(0x90),'startup-only setting must not change the live key on Save'
            stop();app=App(executable,folder).start();wait_for(lambda:not lock_state(0x90))
            toggle(0x90);time.sleep(.2);assert lock_state(0x90)
            result['numlock_startup_on_off_and_manual_override']=True
            print('PASS: Num Lock on/off startup, startup-only application, manual override and persistence.',flush=True)
            stop();folder=root/'devices';folder.mkdir()
            app=App(executable,folder).start(f'[Setting]\nAutoStart=0\nSound=0\nDisplay=0\nControl=0\nNumLockOnStartup={int(lock_state(0x90))}\n')
            events=[]
            def attach():
                nonlocal session
                session=frida.attach(app.process.pid);script=session.create_script(FIXTURE)
                def message(item,data):
                    assert item['type']=='send',item
                    events.append(item['payload'])
                script.on('message',message);script.load();return script
            script=attach()
            gui.SendMessage(app.main,0x111,0x8021,0)
            def devices_ready():
                rows=popup(app)
                return rows if sum('Test wireless' in row['text'] for row in rows)>=3 else None
            rows=wait_for(devices_ready,timeout=8)
            assert not any('Malformed array battery' in row['text'] or 'Boolean battery flag' in row['text'] for row in rows)
            popup(app,output/'battery-hover-menu.png')
            candidates=[row for row in rows if 0x9000<=row['id']<=0x9fff and 'Test wireless' in row['text']]
            headset=next(row for row in candidates if 'headset' in row['text'])
            keyboard=next(row for row in candidates if 'keyboard' in row['text'])
            unknown=next(row for row in candidates if 'mouse' in row['text'])
            assert '63%' in headset['text'] and '88%' in keyboard['text'] and '电量未知' in unknown['text']
            for row in [headset,unknown,keyboard]:
                gui.SendMessage(app.main,0x111,row['id'],0)
                wait_for(lambda:any(e.get('id')==2 and e['action'] in [0,1] and row['text'].split(' — ')[0] in e['tip'] for e in events))
                rows=popup(app)
                assert sum(row['checked'] for row in rows if 0x9000<=row['id']<=0x9fff)==1
            assert all(event['id'] in [1,2] for event in events if event['kind']=='tray')
            result['device_list_name_levels_unknown_and_single_battery_icon']=True
            saved=read_ini(folder/'config.ini')['Setting']['batterydeviceid'];assert saved
            stop();app=App(executable,folder).start();events.clear();script=attach()
            gui.SendMessage(app.main,0x111,0x8021,0)
            wait_for(lambda:any(e.get('id')==2 and e['action']==0 for e in events),timeout=8)
            rows=popup(app)
            chosen=next(row for row in rows if row['checked'] and 0x9000<=row['id']<=0x9fff)
            gui.SendMessage(app.main,0x111,chosen['id'],0)
            wait_for(lambda:any(e.get('id')==2 and e['action']==2 for e in events))
            assert not read_ini(folder/'config.ini')['Setting'].get('batterydeviceid')
            result['selection_restart_and_uncheck']=True
            print('PASS: device menu percentages/unknown, one battery icon only, selection restart and uncheck.',flush=True)
            script.exports_sync.set_level(0,18)
            def refresh():
                before=sum(e['kind']=='scan_completed' for e in events)
                gui.SendMessage(app.main,0x111,0x8021,0)
                wait_for(lambda:sum(e['kind']=='scan_completed' for e in events)>before,timeout=8)
                time.sleep(.06)
            refresh();refresh()
            warnings=lambda:[e for e in events if e.get('flags',0)&0x10]
            wait_for(lambda:len(warnings())>=1)
            assert '18%' in warnings()[-1]['info']
            count=len(warnings());refresh();assert len(warnings())==count
            script.exports_sync.set_level(0,5);refresh();refresh()
            wait_for(lambda:len(warnings())>count)
            assert '5%' in warnings()[-1]['info']
            result['low_battery_debounce_cooldown_and_escalation']=True
            print('PASS: low-battery notification request, repeated-warning suppression and critical escalation; test balloons suppressed.',flush=True)
    finally:
        stop()
        win32api.SetCursorPos(saved_cursor)
    (output/'results.json').write_text(json.dumps(result,indent=2),encoding='utf-8')
    return result

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--exe',type=Path,required=True);parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args();run(args.exe.resolve(),args.output.resolve())
