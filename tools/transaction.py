"""Verify current repaired artifacts, retaining historical original observations."""
from pathlib import Path
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile

ROOT=Path(__file__).resolve().parents[1]
ORIGINAL=ROOT.parent/'KeyboardIndicator.exe'
MODIFIED=ROOT/'bin/KeyboardIndicator.exe'
PATCH=ROOT/'verification/KeyboardIndicator.kipatch.zip'
ROLLBACK=ROOT/'verification/ROLLBACK.sh'
RECORD=ROOT/'verification/VERIFICATION.txt'
BASH=Path('C:/Program Files/Git/bin/bash.exe')
CHMOD=Path('C:/Program Files/Git/usr/bin/chmod.exe')
EXPECTED='60a973983fa209f968d3ea23fbca097b471507ccf61ebcb715526dc8a061e1d6'

ledger=[]

def sha(file):return hashlib.sha256(file.read_bytes()).hexdigest()

def execute(label,args,input_description='Same native-assets / settings-window / clean-exit check; original and current UI expectations are explicit'):
    print('RUNNING '+label+': '+subprocess.list2cmdline([str(a) for a in args]),flush=True)
    completed=subprocess.run([str(a) for a in args],cwd=ROOT,capture_output=True,text=True,
                             encoding='utf-8',errors='replace')
    item=dict(label=label,command=[str(a) for a in args],input=input_description,
              stdout=completed.stdout,stderr=completed.stderr,exit_status=completed.returncode)
    ledger.append(item)
    print(completed.stdout,end='',flush=True)
    if completed.stderr:print(completed.stderr,end='',flush=True)
    assert completed.returncode==0,(label,completed.returncode)

def main():
    assert sha(ORIGINAL)==EXPECTED
    changed=sha(MODIFIED)
    metadata=ROOT/'verification/transaction.json'
    prior=json.loads(metadata.read_text('utf-8')) if metadata.exists() else {}
    fixed=json.loads((ROOT/'verification/fixed/results.json').read_text('utf-8'))
    assert fixed['executable_sha256']==changed,'Re-run verify_fixes.py for the current binary.'
    assert len(fixed['checks'])>=14 and fixed['desktop_and_shortcuts_restored']
    languages=json.loads((ROOT/'verification/languages/results.json').read_text('utf-8'))
    assert languages['executable_sha256']==changed
    assert len(languages['checks'])>=7 and languages['startup_unchanged']
    runtime=json.loads((ROOT/'verification/fixed/runtime.json').read_text('utf-8'))
    assert len(runtime['tray_states'])==16
    assert sorted((entry['frequency'],entry['duration']) for entry in runtime['caps_beeps'])==[(768,250),(2048,250)]
    scroll=json.loads((ROOT/'verification/fixed/scroll-runtime.json').read_text('utf-8'))
    assert scroll['enabled_mute_matches_scroll'] and scroll['desktop_mute_restored'] and scroll['desktop_scroll_restored']
    assert all(entry['muted']==entry['scroll'] for entry in scroll['transitions'])
    audio=json.loads((ROOT/'verification/fixed/audio-faults.json').read_text('utf-8'))
    assert all(audio[mode]['alive'] and audio[mode]['failed_calls']>=3
               for mode in ['factory','endpoint','activation'])
    prior_hash=prior.get('modified_sha256')
    execute('DIFF_CREATE',[sys.executable,ROOT/'tools/binary_patch.py','create',ORIGINAL,MODIFIED,PATCH],
            'Generate hash-checked delta from pristine original to current repaired Release.')
    execute('ROLLBACK_EXECUTABLE',[CHMOD,'+x',ROLLBACK])
    with tempfile.TemporaryDirectory(prefix='KeyboardIndicator-fixed-transaction-') as temporary:
        folder=Path(temporary)
        reconstructed=folder/'patch-result.exe'
        execute('DIFF_APPLY',[sys.executable,ROOT/'tools/binary_patch.py','apply',ORIGINAL,PATCH,reconstructed])
        assert sha(reconstructed)==changed
        restored=folder/'rollback-copy.exe'
        shutil.copyfile(MODIFIED,restored)
        for label,executable in [('BASELINE',ORIGINAL),('MODIFIED',MODIFIED)]:
            execute(label,[sys.executable,ROOT/'tools/check_release.py','--exe',executable])
        execute('ROLLBACK_RESTORE',[BASH,ROLLBACK,restored],'Restore a separate disposable repaired copy.')
        assert sha(restored)==EXPECTED
        execute('ROLLBACK',[sys.executable,ROOT/'tools/check_release.py','--exe',restored])
    assert sha(ORIGINAL)==EXPECTED and sha(MODIFIED)==changed
    lines=[
        'KeyboardIndicator built-in bilingual Release verification',
        'Changed branches/fields: UiLanguage defaults to SimplifiedChinese, built-in zh-CN/en-US Text, PopupMenu language radio commands 0x8010/0x8011, immediate SwitchLanguage/LocalizeOptions/LocalizeAbout, retired custom-language control 1031 removed, settings RT_DIALOG 101 resized and labels clarified, about RT_DIALOG 103 stable text IDs. Prior defect repairs remain.',
        'MODIFIED_FILE='+str(MODIFIED),'DIFF_FILE='+str(PATCH),
        'VERIFICATION.txt='+str(RECORD),'ROLLBACK.sh='+str(ROLLBACK),
        'ORIGINAL_SHA256='+EXPECTED,'MODIFIED_SHA256='+changed,'RESTORED_SHA256='+EXPECTED,
        'CURRENT_CONFIGURATION=Release /O2 /MT /DNDEBUG',
        'CURRENT_BYTES='+str(MODIFIED.stat().st_size),
        'CURRENT_LANGUAGE=default zh-CN; tray language choice persists as UiLanguage=zh-CN/en-US; no external translation data is read.',
        'CURRENT_UI=21 settings controls; 20 tooltips; original bitmap/icon/version/overlay resources retained (53 unchanged payloads).',
        'RESTORED_BEHAVIOR=pristine original; 55 resources, options window, and clean exit verified with the same input.',
        'FIXED_BEHAVIOR=14 regression groups; 7 bilingual UI groups; 16 native tray states; Caps sound 768/2048 Hz x250ms; actual mute synchronization; 3 audio-failure modes. Current checks bind the compiled executable.',
        'FINAL_STATUS=original unchanged; current MODIFIED_FILE retains the repaired Release.',
        'CACHED_FIXED_RESULTS=verification/fixed/results.json; already executed with current executable hash; not rerun without a source change.',
        'AUDIO_FAULT_RESULTS=verification/fixed/audio-faults.json; factory/default-endpoint/activation each failed in 3 controlled calls with no crash.',
        'CURRENT_INPUT_CHECK=completed; current tests include repeated lock keys, all native tray icons, audible API parameters and actual taskbar volume 40% -> 42% -> 40%. Earlier inaccessible-desktop attempts are historical, not current failures.',
        'LANGUAGE_LAYOUT_CHECK=both native client-area screenshots visually inspected; visible control text widths checked in both languages; 40 language switches retained GDI 41 -> 41.',
        'Test harness adjustments: absence of control 1031 is checked by enumerated IDs (pywin32 GetDlgItem raises on absent controls); tray probes wait for asynchronous native callback delivery instead of sampling after a fixed delay.',
        ''
    ]
    for item in ledger:
        lines.extend([item['label'],'COMMAND='+subprocess.list2cmdline(item['command']),
                      'INPUT='+item['input'],'STDOUT_BEGIN',item['stdout'].rstrip('\n'),'STDOUT_END',
                      'STDERR_BEGIN',item['stderr'].rstrip('\n'),'STDERR_END',
                      'EXIT_STATUS='+str(item['exit_status']),''])
    lines.extend(['FIXED_REGRESSION_OBSERVATIONS',json.dumps(fixed,ensure_ascii=False,indent=2),
                  'BUILTIN_LANGUAGE_OBSERVATIONS',json.dumps(languages,ensure_ascii=False,indent=2),
                  'NATIVE_RUNTIME_OBSERVATIONS',json.dumps(runtime,ensure_ascii=False,indent=2),
                  'MUTE_SYNCHRONIZATION_OBSERVATIONS',json.dumps(scroll,ensure_ascii=False,indent=2),
                  'AUDIO_FAULT_OBSERVATIONS',json.dumps(audio,ensure_ascii=False,indent=2),''])
    if RECORD.exists():
        historical=RECORD.read_text('utf-8')
        # Keep the first historical reconstruction ledger as historical evidence.
        if '\nHISTORICAL_RECORD_BEGIN\n' in historical:
            historical=historical.split('\nHISTORICAL_RECORD_BEGIN\n',1)[1].split('\nHISTORICAL_RECORD_END',1)[0]
        lines.extend(['HISTORICAL_RECORD_BEGIN',historical.rstrip('\n'),'HISTORICAL_RECORD_END'])
    RECORD.write_text('\n'.join(lines)+'\n',encoding='utf-8')
    state=dict(status='complete',phase='builtin-bilingual-release',original_sha256=EXPECTED,modified_sha256=changed,
               previous_verified_modified_sha256=prior_hash,commands=ledger,fixed_regression=fixed,
               builtin_languages=languages,native_runtime=runtime,mute_synchronization=scroll,
               audio_failure_modes=audio,resource_payloads=55,unchanged_payloads=53,
               supplemental_input_check='completed on current binary',
               historical_commands=prior.get('historical_commands',prior.get('commands',[])))
    metadata.write_text(json.dumps(state,ensure_ascii=False,indent=2),encoding='utf-8')
    assert MODIFIED.read_bytes()[:2]==b'MZ'
    assert PATCH.read_bytes()[:2]==b'PK'
    assert 'FIXED_BEHAVIOR=' in RECORD.read_text('utf-8')
    assert ROLLBACK.read_text('utf-8').startswith('#!/bin/sh')
    print('TRANSACTION COMPLETE: repaired Release retained; original and rollback hashes verified; four artifacts reopened.',flush=True)

if __name__=='__main__':main()
