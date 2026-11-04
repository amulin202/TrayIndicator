"""Compare observed behavior and native client-area rendering, without tolerances."""
import argparse
import json
from pathlib import Path
from PIL import Image,ImageChops


def compare(baseline,candidate):
    for file in ['results.json','runtime.json','scroll-runtime.json']:
        left=json.loads((baseline/file).read_text('utf-8'))
        right=json.loads((candidate/file).read_text('utf-8'))
        differences=[key for key in left if left[key]!=right.get(key)]
        assert not differences,(file,differences)
    for file in ['options.png','about.png','localized-options.png']:
        with Image.open(baseline/file) as a,Image.open(candidate/file) as b:
            assert a.size==b.size,(file,a.size,b.size)
            diff=ImageChops.difference(a.convert('RGB'),b.convert('RGB'))
            assert not diff.getbbox(),(file,diff.getbbox())
    print(f'COMPARE: {candidate.name} matches baseline; all behavior fields and 3 client screenshots identical.')


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--baseline',type=Path,required=True)
    parser.add_argument('--candidate',type=Path,required=True)
    args=parser.parse_args()
    compare(args.baseline,args.candidate)
