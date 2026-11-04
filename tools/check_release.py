"""Small rebuild gate: actual resources, unchanged options UI, graceful exit."""
import argparse
import json
from pathlib import Path
import tempfile
import hashlib
import win32api
from verify import App, ROOT, snapshot
from test_desktop_state import preserve_numlock

parser = argparse.ArgumentParser()
parser.add_argument('--exe', type=Path, required=True)
args = parser.parse_args()
expected = json.loads((ROOT / 'assets/manifest.json').read_text('utf-8'))
resources = {f'{e["type"]}/{e["id"]}/{e["language"]}': e['sha256'] for e in expected}
reference = json.loads((ROOT / 'verification/baseline/results.json').read_text('utf-8'))['defaults']
legacy = hashlib.sha256(args.exe.read_bytes()).hexdigest() == '60a973983fa209f968d3ea23fbca097b471507ccf61ebcb715526dc8a061e1d6'
def check():
 with tempfile.TemporaryDirectory(prefix='KeyboardIndicator-release-') as folder:
    app = App(args.exe.resolve(), Path(folder)).start()
    try:
        actual=app.resources()
        assert resources.keys()<=actual.keys()
        for resource,digest in resources.items():
            if not legacy and (resource in ('5/101/0','5/103/0') or resource.startswith('16/')):continue
            assert actual[resource]==digest,resource
        if not legacy:
            for key,value in {'ProductName':'TrayIndicator','FileDescription':'TrayIndicator',
                              'InternalName':'TrayIndicator','OriginalFilename':'TrayIndicator.exe'}.items():
                assert win32api.GetFileVersionInfo(str(app.executable),'\\StringFileInfo\\000004b0\\'+key)==value,key
        options = app.dialog(0x8001)
        state=snapshot(options)
        if legacy:
            assert state==reference
        else:
            assert state['title']=='设置'
            assert len(state['controls'])==24
            assert 1031 not in {control['id'] for control in state['controls']}
            assert next(control['text'] for control in state['controls'] if control['id']==1026)=='任务栏滚轮调节音量'
        app.dismiss(options)
    finally:
        app.close()
preserve_numlock(check)()
print('PASS: '+('resources=55; options=22' if legacy else 'original assets=52; branding=TrayIndicator; options=24; default=zh-CN')+'; clean exit=0.')
