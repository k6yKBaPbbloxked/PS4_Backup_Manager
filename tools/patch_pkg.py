"""Package an update of this application against one verified full release."""
from hashlib import sha256
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

CID = 'IV0000-CUSA99001_00-CUSTOMBACKUP0000'
PLAYGO = ('playgo-chunk.dat', 'playgo-chunk.sha', 'playgo-manifest.xml')


def check(ok, error):
    if not ok:
        raise ValueError(error)


def inspect(path, category, version, flags):
    data = path.read_bytes()
    check(data[:4] == b'\x7fCNT' and data[64:101] == CID.encode() + b'\0', 'wrong package')
    check(struct.unpack_from('>II', data, 0x74) == (0x1a, flags), 'wrong package type')
    count, table = struct.unpack_from('>I4xI', data, 16)
    check(0 < count <= 128 and table+count*32 <= len(data), 'entry table')
    entries = {}
    for i in range(count):
        key, start, size = struct.unpack_from('>I12xII', data, table+32*i)
        check(key not in entries and start+size <= len(data), 'entry bounds')
        entries[key] = data[start:start+size]
    sfo = entries[0x1000]
    check(sfo[:4] == b'\0PSF', 'param.sfo')
    keys, values, n = struct.unpack_from('<III', sfo, 8)
    info = {}
    for i in range(n):
        k, fmt, length, _, off = struct.unpack_from('<HHIII', sfo, 20+16*i)
        if fmt == 0x204:
            name = sfo[keys+k:values].split(b'\0')[0].decode()
            info[name] = sfo[values+off:values+off+length].rstrip(b'\0').decode()
    check(info['TITLE_ID'] == 'CUSA99001' and info['CONTENT_ID'] == CID and
          info['CATEGORY'] == category and info['APP_VER'] == version, 'SFO identity')
    return entries, info


def build(base, base_sha, base_version, version, builder):
    check(sha256(base.read_bytes()).hexdigest() == base_sha, 'base SHA-256')
    check(version > base_version, 'patch version must increase')
    orig, info = inspect(base, 'gd', base_version, 0x0a000000)
    inspect(Path('PS4BACKUP.pkg'), 'gd', version, 0x0a000000)
    with tempfile.TemporaryDirectory(dir='build/patch') as tmp:
        root = Path(tmp).resolve()
        src = Path('build/pkg')
        sysdir = root/'sce_sys'
        (sysdir/'app').mkdir(parents=True)
        # Shared libraries and the padding file remain in the base package.
        for name in ['eboot.bin', 'ca-bundle.pem', 'sce_sys/icon0.png', 'sce_sys/param.sfo']:
            shutil.copyfile(src/name, root/name)
        for i, name in enumerate(PLAYGO):
            (sysdir/'app'/name).write_bytes(orig[0x1001+i])
        for key, value, length in [('CATEGORY', 'gp', 4), ('VERSION', info['VERSION'], 8)]:
            subprocess.run(['dotnet', builder, 'sfo_setentry', sysdir/'param.sfo', key,
                            '--type', 'Utf8', '--maxsize', str(length), '--value', value], check=True)
        gp = ET.parse(src/'project.gp4')
        gp.find('volume/volume_type').text = 'pkg_ps4_patch'
        gp.find('volume/package').set('app_path', str(base.resolve()))
        dirs = gp.find('rootdir')
        dirs.clear()
        ET.SubElement(ET.SubElement(dirs, 'dir', targ_name='sce_sys'), 'dir', targ_name='app')
        files = gp.find('files')
        files[:] = []
        for f in sorted(root.rglob('*')):
            if f.is_file():
                name = f.relative_to(root).as_posix()
                ET.SubElement(files, 'file', targ_path=name, orig_path=name)
        gp.write(root/'patch.gp4', encoding='utf-8', xml_declaration=True)
        subprocess.run(['dotnet', builder, 'pkg_build', root/'patch.gp4', root], check=True)
        patch = root/(CID+'.pkg')
        contents, params = inspect(patch, 'gp', version, 0x68000000)
        check(params['VERSION'] == info['VERSION'], 'base version')
        for i in range(3):
            check(contents[0x1001+i] and contents[0x1008+i] == orig[0x1001+i], 'PlayGo mismatch')
        check(patch.stat().st_size < Path('PS4BACKUP.pkg').stat().st_size, 'unexpected patch size')
        patch.replace('PS4BACKUP_PATCH.pkg')
        print('PASS: gp', version, 'for gd', base_version, 'with matching base PlayGo metadata')


if __name__ == '__main__':
    build(Path(sys.argv[1]), *sys.argv[2:])
