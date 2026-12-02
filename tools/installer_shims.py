"""The Windows installer helpers a package ships; a release package fails without them."""
import os
from pathlib import Path

REQUIRED = ['CEAppMgr.exe', 'CondMgr.dll', 'HSAPI.dll', 'HotSync.exe', 'HsLog20.dll', 'InstAide.dll',
            'Instapp.exe', 'PalmConduitHost.exe', 'RunInstaller.exe', 'Sync20.dll']


def shim_files(root):
    """Regular files of the shims folder (FROND_SHIMS, else out/installer-shims), as (path, relative name)."""
    folder = Path(os.environ.get('FROND_SHIMS') or Path(root) / 'out/installer-shims')
    missing = [name for name in REQUIRED if not (folder / name).is_file()]
    if missing:
        raise SystemExit(f'Installer shims missing from {folder}: {", ".join(missing)} (run make installer-shims)')
    return [(p, p.relative_to(folder).as_posix()) for p in sorted(folder.rglob('*')) if p.is_file() and not p.is_symlink()]
