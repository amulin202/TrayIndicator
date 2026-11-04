"""Run the UI comparison scenarios and actual native API probes."""
import argparse
from pathlib import Path
import probe_runtime
import probe_scroll
import verify
import verify_fixes
import probe_fixed_runtime
import verify_languages
import verify_battery

parser=argparse.ArgumentParser()
parser.add_argument('--exe',type=Path,required=True)
parser.add_argument('--output',type=Path,required=True)
parser.add_argument('--legacy',action='store_true',help='Validate the unmodified original and its known faults.')
args=parser.parse_args()
if args.legacy:
    verify.run(args.exe.resolve(),args.output.resolve())
    probe_runtime.run(args.exe.resolve(),args.output.resolve())
else:
    verify_languages.run(args.exe.resolve(),args.output.resolve()/'languages')
    verify_battery.run(args.exe.resolve(),args.output.resolve()/'battery')
    verify_fixes.run(args.exe.resolve(),args.output.resolve())
    probe_fixed_runtime.run(args.exe.resolve(),args.output.resolve()/'runtime.json')
probe_scroll.run(args.exe.resolve(),args.output.resolve()/'scroll-runtime.json')
print('VALIDATED: '+('legacy observations' if args.legacy else 'repaired behavior')+'; UI, resources, audio, and cleanup.')
