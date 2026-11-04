"""Import HaloBattery's MIT-licensed pictograms as native application assets."""
import argparse
import importlib.util
from pathlib import Path
import sys
from PIL import Image,ImageDraw

ROOT=Path(__file__).resolve().parents[1]

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--source',type=Path,default=Path('E:/源码/Python/HaloBattery'))
    args=parser.parse_args()
    sys.dont_write_bytecode=True
    spec=importlib.util.spec_from_file_location('halobattery_art',args.source/'halo/icons.py')
    icons=importlib.util.module_from_spec(spec);spec.loader.exec_module(icons)
    target=ROOT/'assets/halobattery';target.mkdir(parents=True,exist_ok=True)
    kinds=['bluetooth','mouse','keyboard','headset','gamepad','dualshock','dualsense']
    declarations=['// Pictograms rendered directly from HaloBattery halo/icons.py (MIT).',
                  '// Copyright (c) 2026 Halo Battery contributors. See assets/halobattery/LICENSE.txt.',
                  'LANGUAGE 0, 0']
    for theme in range(2):
        for index,kind in enumerate(kinds):
            image=Image.new('RGBA',(icons.S,icons.S),(0,0,0,0))
            draw=ImageDraw.Draw(image)
            function,dx,dy,size=icons.PICTOS[kind]
            color=(0,0,0,255) if theme else (255,255,255,255)
            function(draw,32+dx,32+dy,size,color)
            image=image.resize((64,64),Image.Resampling.LANCZOS)
            filename=f'{kind}_{"light" if theme else "dark"}.png'
            image.save(target/filename)
            declarations.append(f'{2000+theme*16+index} RCDATA "assets/halobattery/{filename}"')
    (target/'LICENSE.txt').write_bytes((args.source/'LICENSE').read_bytes())
    declarations.append('2200 RCDATA "assets/halobattery/LICENSE.txt"')
    (ROOT/'battery_art.rc').write_text('\n'.join(declarations)+'\n',encoding='utf-8')
    print('HaloBattery artwork: 14 pictograms and original MIT notice imported.')

if __name__=='__main__':main()
