"""Run one EXE alone, inspect real generic devices, and isolate Android-server absence."""
import argparse
from contextlib import ExitStack
from pathlib import Path
import tempfile
import re
import shutil
import subprocess
import frida
import win32gui as gui
from verify import App,wait_for,screenshot,process_windows
from verify_battery import popup
from verify_extended import has_control
from test_desktop_state import preserve_numlock,preserve_startup

BLOCK_ADB=r'''
let starts=0;
Interceptor.attach(Process.getModuleByName('kernel32.dll').getExportByName('CreateProcessW'),{
 onEnter(args){if(!args[1].isNull()&&args[1].readUtf16String().endsWith(' start-server')){starts++;send({start:true,hidden:!!(args[5].toUInt32()&0x08000000)});}}
});
rpc.exports={starts(){return starts;}};
const winsock=Process.getModuleByName('ws2_32.dll');
const setError=new NativeFunction(winsock.getExportByName('WSASetLastError'),'void',['int']);
Interceptor.attach(winsock.getExportByName('connect'),{
 onEnter(args){this.block=!args[1].isNull() && args[2].toInt32()>=16 && args[1].add(2).readU16()===0xad13 && args[1].add(4).readU32()===0x0100007f;},
 onLeave(ret){if(this.block){ret.replace(-1);setError(10061);this.lastError=10061;}}
});
'''

@preserve_numlock
@preserve_startup
def run(executable,output):
    output.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='TrayIndicator-single-') as app_dir,tempfile.TemporaryDirectory(prefix='TrayIndicator-data-') as data_dir,ExitStack() as cleanup:
        folder=Path(app_dir);data=Path(data_dir);app=App(executable,folder).start(data_folder=data);cleanup.callback(app.close)
        adb=shutil.which('adb.exe');assert adb,'This live-device check requires an installed Android SDK'
        attached=subprocess.check_output([adb,'devices'],text=True,encoding='utf-8').splitlines()
        models=[]
        for row in attached:
            fields=row.split()
            if len(fields)==2 and fields[1]=='device' and not fields[0].startswith('emulator-'):
                virtual=subprocess.check_output([adb,'-s',fields[0],'shell','getprop','ro.kernel.qemu'],text=True,encoding='utf-8',timeout=5).strip()
                boot_virtual=subprocess.check_output([adb,'-s',fields[0],'shell','getprop','ro.boot.qemu'],text=True,encoding='utf-8',timeout=5).strip()
                if virtual=='1' or boot_virtual in ('1','true'):continue
                model=subprocess.check_output([adb,'-s',fields[0],'shell','getprop','ro.product.model'],text=True,encoding='utf-8',timeout=5).strip()
                if model:models.append(model)
        assert models,'Connect an authorized physical Android device for this live check'
        def ready():
            rows=popup(app)
            names=[row['text'] for row in rows if 0x9000<=row['id']<=0x9fff]
            return names if all(any(model in text and re.search(r'\d+%',text) for text in names) for model in models) and not any('Receiver（键盘）' in text or 'Receiver（鼠标）' in text for text in names) else None
        names=wait_for(ready,timeout=12)
        assert [path.name for path in folder.iterdir()]==['TrayIndicator.exe']
        assert not (data/'config.ini').exists()
        print('LIVE DEVICES: '+' | '.join(names),flush=True)
        gui.SendMessage(app.main,0x111,0x8023,0)
        panel=wait_for(lambda:next((h for h in process_windows(app.process.pid) if has_control(h,1200)),None))
        screenshot(panel,output/'live-devices.png');gui.PostMessage(panel,0x111,2,0)
        session=frida.attach(app.process.pid);cleanup.callback(session.detach)
        events=[];script=session.create_script(BLOCK_ADB)
        script.on('message',lambda item,data:events.append(item['payload']) if item['type']=='send' else None)
        script.load();gui.SendMessage(app.main,0x111,0x8021,0)
        def disconnected_server():
            rows=popup(app)
            return next((row for row in rows if any(model in row['text'] for model in models) and '电量未知' in row['text']),None)
        fallback=wait_for(disconnected_server,timeout=12)
        assert script.exports_sync.starts()>=1 and all(event['hidden'] for event in events),events
        assert [path.name for path in folder.iterdir()]==['TrayIndicator.exe']
        assert not (data/'config.ini').exists()
        script.unload();gui.SendMessage(app.main,0x111,0x8021,0);wait_for(ready,timeout=12)
        print('PASS: installed Android server start is hidden; unreadable transport preserves the device; refresh recovers live battery.',flush=True)
        print('PASS: standalone EXE; live phones and physical receiver; no default config; phone remains visible if this process cannot reach the authorized Android service: '+fallback['text'],flush=True)

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--exe',type=Path,required=True);parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args();run(args.exe.resolve(),args.output.resolve())
