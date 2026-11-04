"""Verify uniform tabs, non-closing Apply, physical-key capture, and system Fn routing."""
import argparse
import ctypes as c
from pathlib import Path
import tempfile
from contextlib import ExitStack
import time
import frida
import win32api
import win32con
import win32gui as gui
from PIL import ImageGrab
from verify import App,wait_for,read_ini
from verify_extended import open_advanced,page,dismiss,assert_layout
from verify_keys_privacy import HOOK,emit
from test_desktop_state import preserve_startup,preserve_numlock

FN_HOOK=r'''
const com=Process.getModuleByName('combase.dll');
const rawString=new NativeFunction(com.getExportByName('WindowsGetStringRawBuffer'),'pointer',['pointer','pointer']);
const fnHandlers=new Map();let fnSender=NULL,failFn=false;const instrumented=new Set();
const abi=Process.pointerSize===4?'stdcall':'win64';
function attachOnce(address,callbacks){const name=address.toString();if(!instrumented.has(name)){instrumented.add(name);Interceptor.attach(address,callbacks);}}
Interceptor.attach(com.getExportByName('RoGetActivationFactory'),{
 onEnter(args){this.fn=!args[0].isNull()&&rawString(args[0],NULL).readUtf16String()==='Windows.UI.Input.SystemButtonEventController';this.out=args[2];},
 onLeave(ret){if(!this.fn)return;
  if(failFn){if(ret.toInt32()>=0){const factory=this.out.readPointer();const release=new NativeFunction(factory.readPointer().add(2*Process.pointerSize).readPointer(),'uint',['pointer'],abi);release(factory);this.out.writePointer(NULL);}ret.replace(ptr('0x80004001'));return;}
  if(ret.toInt32()<0)return;const factory=this.out.readPointer();
  attachOnce(factory.readPointer().add(6*Process.pointerSize).readPointer(),{
   onEnter(args){this.out=args[2];},onLeave(ret){if(ret.toInt32()<0)return;const controller=this.out.readPointer();fnSender=controller;
    for(let kind=0;kind<4;kind++)attachOnce(controller.readPointer().add((6+2*kind)*Process.pointerSize).readPointer(),{
     onEnter(args){this.match=args[0].equals(controller);this.handler=args[1];},
     onLeave(ret){if(this.match&&ret.toInt32()>=0){fnHandlers.set(kind,this.handler);send({fnRegistered:kind});}}
    });
   }
  });
 }
});
rpc.exports={failFn(value){failFn=value;},fnEvents(){
 const result=[];
 for(const [kind,handler] of fnHandlers){
  let handled=false;const keep=[];
  const callback=(f,type,args)=>{const value=new NativeCallback(f,type,args,abi);keep.push(value);return value;};
  const count=kind<2?9:10,vt=Memory.alloc(count*Process.pointerSize),object=Memory.alloc(Process.pointerSize);object.writePointer(vt);
  const methods=[
   callback((self,iid,out)=>{out.writePointer(self);return 0;},'int',['pointer','pointer','pointer']),
   callback(()=>1,'uint',['pointer']),callback(()=>1,'uint',['pointer']),
   callback((self,n,out)=>{n.writeU32(0);out.writePointer(NULL);return 0;},'int',['pointer','pointer','pointer']),
   callback((self,out)=>{out.writePointer(NULL);return 0;},'int',['pointer','pointer']),
   callback((self,out)=>{out.writeS32(0);return 0;},'int',['pointer','pointer']),
   callback((self,out)=>{out.writeU64(0);return 0;},'int',['pointer','pointer'])
  ];
  if(kind>=2)methods.push(callback((self,out)=>{out.writeU8(0);return 0;},'int',['pointer','pointer']));
  methods.push(callback((self,out)=>{out.writeU8(handled?1:0);return 0;},'int',['pointer','pointer']));
  methods.push(callback((self,value)=>{handled=value;return 0;},'int',['pointer','bool']));
  methods.forEach((f,index)=>vt.add(index*Process.pointerSize).writePointer(f));
  const invoke=new NativeFunction(handler.readPointer().add(3*Process.pointerSize).readPointer(),'int',['pointer','pointer','pointer'],abi);
  const status=invoke(handler,fnSender,object);result.push({kind,handled,status});
 }
 return result;
}};
'''


def activate(dialog):
    left,top,right,bottom=gui.GetWindowRect(dialog)
    gui.SetWindowPos(dialog,win32con.HWND_TOPMOST,0,0,0,0,win32con.SWP_NOMOVE|win32con.SWP_NOSIZE|win32con.SWP_NOACTIVATE)
    win32api.SetCursorPos((left+100,top+12));win32api.mouse_event(win32con.MOUSEEVENTF_LEFTDOWN,0,0,0,0);win32api.mouse_event(win32con.MOUSEEVENTF_LEFTUP,0,0,0,0)
    wait_for(lambda:gui.GetForegroundWindow()==dialog)


def apply(dialog):
    gui.SendMessage(dialog,0x111,3,0)
    assert gui.IsWindow(dialog),'Apply must keep settings open'


@preserve_startup
@preserve_numlock
def run(executable,output):
    output.mkdir(parents=True,exist_ok=True);app=None;session=None;cursor=gui.GetCursorPos()
    try:
        with tempfile.TemporaryDirectory(prefix='TrayIndicator-controls-') as directory,ExitStack() as cleanup:
            cleanup.callback(lambda:app.close() if app else None)
            folder=Path(directory);app=App(executable,folder).start();basic,dialog=open_advanced(app)
            apply(dialog);assert not (folder/'config.ini').exists(),'Unchanged Apply must not create config'
            for language in (0x8010,0x8011):
                gui.SendMessage(app.main,0x111,language,0);sizes=[]
                for index in range(6):
                    page(app,dialog,index);sizes.append(gui.GetWindowRect(dialog));assert_layout(dialog)
                assert len(set(sizes))==1,sizes
            page(app,dialog,4);activate(dialog)
            session=frida.attach(app.process.pid);script=session.create_script(HOOK+FN_HOOK);events=[]
            def message(item,data):
                assert item['type']=='send',item
                events.append(item['payload'])
            script.on('message',message);script.load()
            list_control=gui.GetDlgItem(dialog,1301);original_count=gui.SendMessage(list_control,0x1004,0,0)
            def capture(key):
                activate(dialog);gui.SendMessage(dialog,0x111,1302,0)
                wait_for(lambda:gui.GetWindowText(gui.GetDlgItem(dialog,1302)) in ('取消捕获','Cancel capture'))
                emit(key);emit(key,True)
                wait_for(lambda:gui.GetWindowText(gui.GetDlgItem(dialog,1302)) in ('捕获按键…','Capture key...'))
            capture(0xb3)
            assert gui.SendMessage(list_control,0x1004,0,0)==original_count+1
            assert any(e.get('key')==0xb3 and e['blocked'] for e in events),events
            capture(0xb3);assert gui.SendMessage(list_control,0x1004,0,0)==original_count+1,'Repeated capture must not duplicate a key'
            capture(0x1b);assert gui.IsWindow(dialog) and gui.SendMessage(list_control,0x1004,0,0)==original_count+1
            gui.SendMessage(dialog,0x111,1302,0);page(app,dialog,0);page(app,dialog,4)
            assert gui.GetWindowText(gui.GetDlgItem(dialog,1302))=='Capture key...'
            assert 'cancel' in gui.GetWindowText(gui.GetDlgItem(dialog,1312)).lower()
            app.set_check(basic,1022,False);app.set_check(dialog,1300,True);app.set_check(dialog,1303,True)
            apply(dialog)
            cfg=read_ini(folder/'config.ini')['Setting'];assert cfg['sound']=='0' and cfg['blockfn']=='1' and cfg['disabledkeys']=='179'
            before=((folder/'config.ini').read_bytes(),(folder/'config.ini').stat().st_mtime_ns);apply(dialog)
            assert ((folder/'config.ini').read_bytes(),(folder/'config.ini').stat().st_mtime_ns)==before
            assert 'Compatibility' in gui.GetWindowText(gui.GetDlgItem(dialog,1314))
            status=gui.SendMessage(app.main,0x8018,0,0)&0xffffffff
            if status==0:
                routed=script.exports_sync.fn_events();assert len(routed)==4 and all(row['handled'] and row['status']==0 for row in routed),routed
                print('PASS: all four registered system Fn event handlers mark simulated events handled; no vendor mapping or key capture.',flush=True)
            else:
                assert status&0x80000000 and 'unavailable' in gui.GetWindowText(gui.GetDlgItem(dialog,1314)),hex(status)
                print('PASS: unavailable system Fn interface is shown honestly and leaves other settings usable: '+hex(status),flush=True)
            gui.RedrawWindow(dialog,None,None,0x185);time.sleep(.15)
            ImageGrab.grab(bbox=gui.GetWindowRect(dialog)).save(output/'keys-fn-apply.png')
            app.set_check(dialog,1303,False);apply(dialog)
            if status==0:assert all(not row['handled'] for row in script.exports_sync.fn_events())
            app.set_check(dialog,1303,True);apply(dialog)
            app.set_check(basic,1022,True);app.set_check(dialog,1303,False);dismiss(dialog)
            cfg=read_ini(folder/'config.ini')['Setting'];assert cfg['sound']=='0' and cfg['blockfn']=='1'
            basic,dialog=open_advanced(app);page(app,dialog,4)
            assert gui.SendMessage(gui.GetDlgItem(dialog,1303),0xf0,0,0)==1
            assert gui.SendMessage(gui.GetDlgItem(dialog,1301),0x1004,0,0)==original_count+1,'Custom captured key must survive reopening'
            # Closing the dialog while its captured press is held must still swallow the release.
            activate(dialog);gui.SendMessage(dialog,0x111,1302,0);events.clear();emit(0xb3);dismiss(dialog);emit(0xb3,True)
            assert len([e for e in events if e.get('key')==0xb3 and e['blocked']])==2,events
            gui.SendMessage(app.main,0x111,0x8030,0)
            if status==0:assert all(not row['handled'] for row in script.exports_sync.fn_events())
            print('PASS: uniform bilingual tabs; Apply stays open and preserves no-op files; Cancel keeps applied values; custom capture deduplicates, persists and cancels cleanly; captured releases stay paired.',flush=True)
            session.detach();session=None
            app.close();app=None
            unavailable=folder/'unavailable';unavailable.mkdir();app=App(executable,unavailable).start()
            session=frida.attach(app.process.pid);script=session.create_script(HOOK+FN_HOOK);script.load();script.exports_sync.fail_fn(True)
            basic,dialog=open_advanced(app);page(app,dialog,4)
            app.set_check(dialog,1300,True);app.set_check(dialog,1303,True);apply(dialog)
            assert gui.SendMessage(app.main,0x8018,0,0)&0xffffffff==0x80004001
            assert '不可用' in gui.GetWindowText(gui.GetDlgItem(dialog,1314))
            assert gui.IsWindow(dialog) and read_ini(unavailable/'config.ini')['Setting']['blockfn']=='1'
            script.exports_sync.fail_fn(False);app.set_check(dialog,1303,False);apply(dialog)
            assert gui.SendMessage(app.main,0x8018,0,0)==1
            app.set_check(dialog,1303,True);apply(dialog);assert gui.SendMessage(app.main,0x8018,0,0)==0
            assert all(row['handled'] for row in script.exports_sync.fn_events())
            dismiss(dialog);session.detach();session=None
            print('PASS: system Fn API failure is reported without closing settings; disabling and re-enabling retries successfully.',flush=True)
    finally:
        if session:session.detach()
        if app:app.close()
        win32api.SetCursorPos(cursor)


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--exe',type=Path,required=True);parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args();run(args.exe.resolve(),args.output.resolve())
