"""Extra native API regressions for the repaired implementation."""
import argparse
from contextlib import ExitStack
import json
from pathlib import Path
import tempfile
import time

import frida
import win32gui as gui

from verify import App,wait_for,toggle,lock_state
from probe_runtime import HOOK,icon_hash,expected_icon
from test_desktop_state import preserve_startup


FAIL_ENDPOINT = r'''
const hooked=new Set();
function releaseOut(output){
 const obj=output.readPointer();
 if(!obj.isNull())new NativeFunction(obj.readPointer().add(8).readPointer(),'uint',['pointer'],'stdcall')(obj);
 output.writePointer(ptr(0));
}
function attachMethod(address,mode){
 const label=address.toString();if(hooked.has(label))return;hooked.add(label);
 Interceptor.attach(address,{
  onEnter(args){this.output=args[mode==='endpoint'?3:4];},
  onLeave(ret){
   if(mode==='activation'||FAILURE_MODE==='endpoint'){
    if(ret.toInt32()>=0)releaseOut(this.output);
    ret.replace(0x80070490);send({kind:'failed',mode:mode});
   }else if(ret.toInt32()>=0){
    const obj=this.output.readPointer();
    if(!obj.isNull())attachMethod(obj.readPointer().add(12).readPointer(),'activation');
   }
  }
 });
}
Interceptor.attach(Process.getModuleByName('ole32.dll').getExportByName('CoCreateInstance'),{
 onEnter(args){this.audio=args[0].readU32()===0xbcde0395;this.output=args[4];},
 onLeave(ret){if(this.audio&&ret.toInt32()>=0){
  const obj=this.output.readPointer();
  if(!obj.isNull())attachMethod(obj.readPointer().add(16).readPointer(),'endpoint');
 }}
});
'''


@preserve_startup
def run(executable,output):
    saved={vk:lock_state(vk) for vk in [0x14,0x90,0x91]}
    app,session=None,None
    result={}
    events=[]
    def stop():
        nonlocal app,session
        if session:session.detach();session=None
        if app:app.close();app=None
    def attach(source):
        nonlocal session
        events.clear()
        session=frida.attach(app.process.pid)
        script=session.create_script(source)
        def receive(item,data):
            if item['type']=='send':events.append(item['payload'])
            else:events.append({'error':item})
        script.on('message',receive);script.load()
        return script
    try:
        with tempfile.TemporaryDirectory(prefix='KeyboardIndicator-fixed-api-') as temporary,ExitStack() as cleanup:
            cleanup.callback(stop)
            app=App(executable,Path(temporary)).start('[Setting]\nAutoStart=0\nDisplay=0\nSound=1\nControl=0\n')
            attach(HOOK)
            for _ in range(2):toggle(0x14);time.sleep(.3)
            beeps=[e for e in events if e.get('kind')=='beep']
            assert sorted((e['frequency'],e['duration']) for e in beeps)==[(768,250),(2048,250)],beeps
            result['caps_beeps']=beeps
            options=app.dialog(0x8001);app.set_check(options,1022,False);app.dismiss(options,save=True)
            states=[]
            for second in [False,True]:
                options=app.dialog(0x8001);app.set_check(options,1025,second);app.dismiss(options,save=True)
                for mask in range(8):
                    for vk,bit in [(0x14,2),(0x90,4),(0x91,1)]:
                        if lock_state(vk)!=bool(mask&bit):toggle(vk)
                    resource=(120 if second else 111)+mask
                    expected_hash=expected_icon(resource)
                    def tray_updated():
                        event=next((e for e in reversed(events) if e.get('kind')=='tray' and e['action']==1),None)
                        return event if event and icon_hash(event['icon'])==expected_hash else None
                    wait_for(tray_updated,timeout=1)
                    states.append({'style':int(second),'mask':mask,'resource':resource})
            assert len([e for e in events if e.get('kind')=='beep'])==2
            result['tray_states']=states
            print('PASS: both tray styles x 8 states; Caps Lock 768/2048 Hz x 250 ms; Sound off.',flush=True)
            session.detach();session=None
            failures={}
            for mode in ['endpoint','activation']:
                attach('const FAILURE_MODE='+json.dumps(mode)+';\n'+FAIL_ENDPOINT)
                options=app.dialog(0x8001);app.set_check(options,1032,True);app.dismiss(options,save=True)
                gui.SendMessage(app.main,0x8009,120,0)
                gui.SendMessage(app.main,0x800a,1,0)
                wait_for(lambda:len([e for e in events if e.get('kind')=='failed'])>=3)
                assert not any('error' in e for e in events),events
                assert app.process.poll() is None
                failures[mode]=len(events)
                session.detach();session=None
            result['audio_failure_no_crash']=failures
            print('PASS: absent default endpoint and failed endpoint activation; app remains responsive.',flush=True)
    finally:
        stop()
        for vk,value in saved.items():
            if lock_state(vk)!=value:toggle(vk)
    output.parent.mkdir(parents=True,exist_ok=True)
    output.write_text(json.dumps(result,indent=2),encoding='utf-8')
    return result


@preserve_startup
def run_audio_failures(executable,output):
    """Fault injection uses only target-process window messages, no desktop input."""
    factory=r'''
Interceptor.attach(Process.getModuleByName('ole32.dll').getExportByName('CoCreateInstance'),{
 onEnter(args){this.audio=args[0].readU32()===0xbcde0395;this.output=args[4];},
 onLeave(ret){if(this.audio){const obj=this.output.readPointer();if(!obj.isNull())
  new NativeFunction(obj.readPointer().add(8).readPointer(),'uint',['pointer'],'stdcall')(obj);
  this.output.writePointer(ptr(0));ret.replace(0x80004005);send({kind:'failed',mode:'factory'});}}
});'''
    result={}
    with tempfile.TemporaryDirectory(prefix='KeyboardIndicator-audio-faults-') as folder:
        app=App(executable,Path(folder)).start('[Setting]\nAutoStart=0\nDisplay=0\nSound=0\nControl=0\nScrollkey=0\nVolume=1\n')
        session=None
        try:
            for mode in ['factory','endpoint','activation']:
                events=[]
                session=frida.attach(app.process.pid)
                script=session.create_script(factory if mode=='factory' else
                    'const FAILURE_MODE='+json.dumps(mode)+';\n'+FAIL_ENDPOINT)
                script.on('message',lambda item,data:events.append(item))
                script.load()
                options=app.dialog(0x8001)
                app.set_check(options,1032,True)
                app.dismiss(options,save=True)
                for message,value in [(0x8009,120),(0x8009,0xff88),(0x800a,1)]:
                    gui.SendMessage(app.main,message,value,0)
                wait_for(lambda:len(events)>=3)
                assert all(e['type']=='send' for e in events),events
                assert app.process.poll() is None
                result[mode]={'failed_calls':len(events),'alive':True}
                session.detach();session=None
                print('PASS audio '+mode+' failure: '+str(len(events))+' calls; no crash.',flush=True)
        finally:
            if session:session.detach()
            app.close()
    output.parent.mkdir(parents=True,exist_ok=True)
    output.write_text(json.dumps(result,indent=2),encoding='utf-8')
    return result


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--exe',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--audio-only',action='store_true')
    args=parser.parse_args()
    (run_audio_failures if args.audio_only else run)(args.exe.resolve(),args.output.resolve())
