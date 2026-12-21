"""Generate anonymous SQLite fixtures and ensure the preview never writes back."""
import hashlib
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys

tmp = Path(sys.argv[1])
root = tmp / 'SAandT_Bkps'
ok = root / '20280229'
partial = root / '20260313'
bad = root / '20260101'
for folder in [ok, partial, bad, root / '20260229', root / '20261301', root / 'other']:
    folder.mkdir(parents=True)
(root / '20260501').write_bytes(b'file')
(root / '20260601').symlink_to(ok)
for name, sql in {
    'app.db': """CREATE TABLE tbl_appinfo(titleId,key,val);
        INSERT INTO tbl_appinfo VALUES ('DEMO','TITLE','Игра'),
        ('DEMO','CONTENT_ID','ID1'),('DEMO','_org_path','/user/app/DEMO');""",
    'av_content_bg.db': 'CREATE TABLE tbl_PhotoVideo_Bg(title,appli_title_id,generator_title_id,content_path,bg_mrid);',
    'addcont.db': 'CREATE TABLE addcont(titles_RUSSIAN,title,title_id,content_id,dir_name);'
}.items():
    db = sqlite3.connect(ok / name)
    db.executescript(sql)
    if name == 'addcont.db':
        db.executemany("INSERT INTO addcont VALUES ('',?,'SAME',?,?)",
                       [(f'Theme {i}',f'id{i}',f'dir{i}') for i in range(10)])
    db.commit()
    db.close()
shutil.copy(ok / 'addcont.db',partial / 'addcont.db')
broken = bytearray((ok / 'app.db').read_bytes())
broken[100] = 0xff
(partial / 'app.db').write_bytes(broken)
(bad / 'app.db').symlink_to(ok / 'app.db')
(bad / 'av_content_bg.db').write_bytes(b'short')
shutil.copy(ok / 'app.db',bad / 'addcont.db')

def snapshot():
    return {f: hashlib.sha256(f.read_bytes()).digest() for f in root.rglob('*') if f.is_file()}

before = snapshot()
subprocess.run([tmp / 'toolset-test',root],check=True)
assert snapshot()==before
