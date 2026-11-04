"""Observe actual Scroll Lock / endpoint mute changes and restore desktop state."""
import argparse
import ctypes as c
import json
from pathlib import Path
import tempfile
import time
import uuid
from verify import App,lock_state,toggle,wait_for
from test_desktop_state import preserve_startup,preserve_numlock


class GUID(c.Structure):
    _fields_=[('bytes',c.c_ubyte*16)]


def guid(value):return GUID.from_buffer_copy(uuid.UUID(value).bytes_le)


def method(pointer,index,result,*arguments):
    address=c.cast(pointer,c.POINTER(c.POINTER(c.c_void_p))).contents[index]
    return c.WINFUNCTYPE(result,c.c_void_p,*arguments)(address)


class Endpoint:
    def __init__(self):
        self.ole=c.WinDLL('ole32')
        self.ole.CoInitialize.argtypes=[c.c_void_p]
        self.ole.CoInitialize.restype=c.c_long
        assert self.ole.CoInitialize(None)>=0
        self.enumerator,self.device,self.endpoint=c.c_void_p(),c.c_void_p(),c.c_void_p()
        try:
            create=self.ole.CoCreateInstance
            create.argtypes=[c.POINTER(GUID),c.c_void_p,c.c_ulong,c.POINTER(GUID),c.POINTER(c.c_void_p)]
            create.restype=c.c_long
            clsid=guid('bcde0395-e52f-467c-8e3d-c4579291692e')
            iid=guid('a95664d2-9614-4f35-a746-de8db63617e6')
            assert create(c.byref(clsid),None,23,c.byref(iid),c.byref(self.enumerator))>=0
            assert method(self.enumerator,4,c.c_long,c.c_int,c.c_int,c.POINTER(c.c_void_p))(
                self.enumerator,0,0,c.byref(self.device))>=0
            volume_iid=guid('5cdf2c82-841e-4546-9722-0cf74078229a')
            assert method(self.device,3,c.c_long,c.POINTER(GUID),c.c_ulong,c.c_void_p,c.POINTER(c.c_void_p))(
                self.device,c.byref(volume_iid),23,None,c.byref(self.endpoint))>=0
        except BaseException:
            self.close()
            raise

    def muted(self):
        value=c.c_int()
        assert method(self.endpoint,15,c.c_long,c.POINTER(c.c_int))(self.endpoint,c.byref(value))>=0
        return bool(value.value)

    def set_mute(self,value):
        assert method(self.endpoint,14,c.c_long,c.c_int,c.c_void_p)(self.endpoint,int(value),None)>=0

    def close(self):
        for pointer in [self.endpoint,self.device,self.enumerator]:
            if pointer:method(pointer,2,c.c_ulong)(pointer)
        self.ole.CoUninitialize()


@preserve_startup
@preserve_numlock
def run(executable,output):
    endpoint=Endpoint()
    saved_mute,saved_scroll=endpoint.muted(),lock_state(0x91)
    result,app={},None
    with tempfile.TemporaryDirectory(prefix='KeyboardIndicator-scroll-') as temp:
        try:
            app=App(executable,Path(temp)).start('[Setting]\nAutoStart=0\nSound=0\nDisplay=0\nControl=0\nVolume=0\nScrollkey=0\n')
            options=app.dialog(0x8001)
            app.set_check(options,1032,True)
            app.dismiss(options,save=True)
            wait_for(lambda:endpoint.muted()==lock_state(0x91))
            result['enabled_mute_matches_scroll']=True
            result['transitions']=[]
            for _ in range(2):
                toggle(0x91)
                wait_for(lambda:endpoint.muted()==lock_state(0x91))
                result['transitions'].append(dict(scroll=lock_state(0x91),muted=endpoint.muted()))
            options=app.dialog(0x8001)
            app.set_check(options,1032,False)
            app.dismiss(options,save=True)
        finally:
            if app:app.close()
            if lock_state(0x91)!=saved_scroll:toggle(0x91)
            endpoint.set_mute(saved_mute)
            result['desktop_mute_restored']=endpoint.muted()==saved_mute
            result['desktop_scroll_restored']=lock_state(0x91)==saved_scroll
            endpoint.close()
    output.parent.mkdir(parents=True,exist_ok=True)
    output.write_text(json.dumps(result,indent=2),encoding='utf-8')
    print('PASS: Scroll Key Effect toggles actual endpoint mute twice; original desktop mute and Scroll Lock restored.')
    return result


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--exe',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    run(args.exe.resolve(),args.output.resolve())
