"""Preserve real startup files while isolated application tests save settings."""
from functools import wraps
from pathlib import Path
from win32com.shell import shell,shellcon


def preserve_numlock(function):
    @wraps(function)
    def guarded(*args,**kwargs):
        from verify import lock_state,toggle
        saved=lock_state(0x90)
        try:
            return function(*args,**kwargs)
        finally:
            if lock_state(0x90)!=saved:toggle(0x90)
    return guarded


def preserve_startup(function):
    @wraps(function)
    def guarded(*args,**kwargs):
        paths=[Path(shell.SHGetFolderPath(0,folder,None,0))/name
               for folder in (shellcon.CSIDL_STARTUP,shellcon.CSIDL_COMMON_STARTUP)
               for name in ('KeyboardIndicator.lnk','TrayIndicator.lnk')]
        saved={path:path.read_bytes() if path.exists() else None for path in paths}
        try:
            return function(*args,**kwargs)
        finally:
            for path,data in saved.items():
                if data is None:
                    if path.exists():path.unlink()
                elif not path.exists() or path.read_bytes()!=data:
                    path.write_bytes(data)
    return guarded
