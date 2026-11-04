"""Package the independently buildable reconstruction and verified evidence."""
from pathlib import Path
import hashlib
import json
import zipfile

ROOT=Path(__file__).resolve().parents[1]
OUTPUT=ROOT.parent/'KeyboardIndicator_源码还原.zip'
files=[]
for name in ['README.md','build.ps1','resources.rc','.gitignore','bin/KeyboardIndicator.exe']:
    files.append(ROOT/name)
for folder in ['src','assets','tools','examples','docs']:
    files.extend(p for p in (ROOT/folder).rglob('*') if p.is_file() and '__pycache__' not in p.parts
                 and str(p.relative_to(ROOT)).replace('\\','/')!='examples/config.zh-CN.ini')
for name in ['decompiled.c','imports.json','dialogs.json','original.memory.bin','KeyboardIndicator.unpacked.exe','bitmaps.png']:
    files.append(ROOT/'analysis'/name)
bugs=ROOT/'analysis/original-bugs'
if bugs.exists():
    files.extend(p for p in bugs.iterdir() if p.is_file())
for name in ['VERIFICATION.txt','transaction.json','KeyboardIndicator.kipatch.zip','ROLLBACK.sh']:
    files.append(ROOT/'verification'/name)
for folder in ['baseline','modified','rollback','fixed','languages']:
    files.extend(p for p in (ROOT/'verification'/folder).rglob('*') if p.is_file())
files=sorted(set(files))
manifest={str(path.relative_to(ROOT)).replace('\\','/'):hashlib.sha256(path.read_bytes()).hexdigest() for path in files}
with zipfile.ZipFile(OUTPUT,'w',compression=zipfile.ZIP_DEFLATED,compresslevel=9) as archive:
    for path in files:
        archive.write(path,'KeyboardIndicator.Recreated/'+str(path.relative_to(ROOT)).replace('\\','/'))
    archive.writestr('KeyboardIndicator.Recreated/PACKAGE_MANIFEST.json',json.dumps(manifest,ensure_ascii=False,indent=2))
with zipfile.ZipFile(OUTPUT) as archive:
    assert archive.testzip() is None
    for path,expected in manifest.items():
        assert hashlib.sha256(archive.read('KeyboardIndicator.Recreated/'+path)).hexdigest()==expected
print(f'PACKAGE: {OUTPUT}; {len(files)} files; {OUTPUT.stat().st_size} bytes; CRC and every file SHA256 verified.')
