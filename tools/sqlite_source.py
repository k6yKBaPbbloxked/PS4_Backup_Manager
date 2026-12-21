"""Install only the pinned public-domain SQLite amalgamation in the build tree."""
import hashlib
import io
import os
from pathlib import Path
import sys
import urllib.request
import zipfile

name = 'sqlite-amalgamation-3550000'
url = 'https://www.sqlite.org/2026/' + name + '.zip'
digest = 'd1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214'
out = Path(sys.argv[1])
if os.environ.get('TOOLSET_SQLITE_ZIP'):
    raw = Path(os.environ['TOOLSET_SQLITE_ZIP']).read_bytes()
else:
    with urllib.request.urlopen(url, timeout=60) as response:
        raw = response.read(4000000)
if hashlib.sha3_256(raw).hexdigest() != digest:
    raise SystemExit('SQLite 3.55.0 SHA3-256 mismatch')
out.mkdir(parents=True, exist_ok=True)
with zipfile.ZipFile(io.BytesIO(raw)) as archive:
    for file in ('sqlite3.h', 'sqlite3.c'):
        (out / file).write_bytes(archive.read(name + '/' + file))
