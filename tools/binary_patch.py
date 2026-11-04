"""Create/apply a hash-checked binary delta (standard ZIP + JSON + literal bytes)."""
import argparse
import hashlib
import json
from pathlib import Path
import zipfile


def digest(data):
    return hashlib.sha256(data).hexdigest()


def create(baseline,modified,patch):
    old,new = baseline.read_bytes(),modified.read_bytes()
    # Fixed-size anchors bound memory and runtime even for compressed PE input.
    # Unmatched spans remain literal bytes in the same hash-checked format.
    block=32
    anchors={old[i:i+block]:i for i in range(0,len(old)-block+1,block)}
    operations,literals,cursor = [],bytearray(),0
    scan=0
    while scan+block<=len(new):
        source=anchors.get(new[scan:scan+block])
        if source is None:
            scan+=1
            continue
        if scan>cursor:
            value=new[cursor:scan]
            operations.append(dict(literal_offset=len(literals),length=len(value)))
            literals.extend(value)
        length=block
        while source+length<len(old) and scan+length<len(new) and old[source+length]==new[scan+length]:
            length+=1
        operations.append(dict(baseline_offset=source,length=length))
        scan+=length
        cursor=scan
    if cursor<len(new):
        operations.append(dict(literal_offset=len(literals),length=len(new)-cursor))
        literals.extend(new[cursor:])
    manifest=dict(format='KeyboardIndicator binary delta 1',baseline_sha256=digest(old),
                  modified_sha256=digest(new),modified_size=len(new),operations=operations)
    patch.parent.mkdir(parents=True,exist_ok=True)
    with zipfile.ZipFile(patch,'w',compression=zipfile.ZIP_DEFLATED,compresslevel=9) as archive:
        archive.writestr('manifest.json',json.dumps(manifest,indent=2))
        archive.writestr('literals.bin',literals)
    print(f'DIFF: {len(operations)} operations; {patch.stat().st_size} bytes.')


def apply(baseline,patch,output):
    old=baseline.read_bytes()
    with zipfile.ZipFile(patch) as archive:
        manifest=json.loads(archive.read('manifest.json'))
        literals=archive.read('literals.bin')
    assert digest(old)==manifest['baseline_sha256'],'Baseline hash mismatch'
    result=bytearray()
    for op in manifest['operations']:
        source=old if 'baseline_offset' in op else literals
        offset=op.get('baseline_offset',op.get('literal_offset'))
        result.extend(source[offset:offset+op['length']])
    assert len(result)==manifest['modified_size']
    assert digest(result)==manifest['modified_sha256'],'Reconstructed hash mismatch'
    output.write_bytes(result)
    print('DIFF_APPLY: reconstructed MODIFIED_FILE; SHA256 verified.')


if __name__=='__main__':
    ap=argparse.ArgumentParser()
    sub=ap.add_subparsers(dest='action',required=True)
    for action in ['create','apply']:
        parser=sub.add_parser(action)
        parser.add_argument('baseline',type=Path)
        parser.add_argument('second',type=Path)
        parser.add_argument('third',type=Path)
    args=ap.parse_args()
    (create if args.action=='create' else apply)(args.baseline,args.second,args.third)
