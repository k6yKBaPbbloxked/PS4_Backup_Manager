"""Generate V3 trees independently of the C writer and exercise the real restore engine."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

tmp = Path(sys.argv[1])
slot = '20261110_1234_00'
disk = tmp / 'console'
(disk / 'user/home/01').mkdir(parents=True)
(disk / 'data').mkdir()
payload = {
    'custom/data/PS4IMPORT/empty': b'',
    'user/av_contents/shot.png': b'new',
    'user/home/01/savedata/a/one': b'game',
    'user/home/01/savedata/a/two': b'keep',
    'user/home/02/savedata/a/one': b'other',
    'system_data_ref/mms/app.db': b'db',
    'user/app/TITLE/app.pkg': b'package',
    'user/home/01/savedata/a/system.db': b'no',
    'user/av_contents/m.mp4.part000': b'x' * (8*1024*1024),
    'user/av_contents/m.mp4.part001': b'end',
}
sha = lambda b: hashlib.sha256(b).digest()

def make(base, files):
    root = base / slot
    hashes = []
    for rel, data in files.items():
        path = root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        hashes.append(sha(rel.encode() + b'\0' + sha(data)))
    meta = dict(format='PS4_NON_DESTRUCTIVE_BACKUP_V3',
                tree_sha256=sha(b''.join(sorted(hashes))).hex(), slot=slot)
    (root / 'manifest.json').write_text(json.dumps(meta,indent=2)+'\n')

make(tmp / 'out',payload)
make(tmp / 'usb/PS4/EXPORT/BACKUP',payload)
make(tmp / 'alternate',{'user/app/file.part001':b'broken'})
subprocess.run([tmp / 'restore-test'], cwd=tmp, check=True)
for path,data in payload.items():
    assert (tmp/'out'/slot/path).read_bytes()==data
assert (disk/'user/av_contents/m.mp4').read_bytes()==payload['user/av_contents/m.mp4.part000']+b'end'
assert (disk/'user/home/01/savedata/a/one').read_bytes()==b'game'
assert (disk/'user/home/01/savedata/a/two').read_bytes()==b'keep'
assert (disk/'user/av_contents/shot.png').read_bytes()==b'old'
assert (disk/'user/av_contents/shot.png.restored-001').read_bytes()==b'new'
assert not (disk/'user/home/02').exists()
assert not (disk/'user/app').exists()
assert not (disk/'system_data').exists()
assert not (disk/'user/home/01/savedata/a/system.db').exists()
