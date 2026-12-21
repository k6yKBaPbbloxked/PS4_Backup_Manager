#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
python3 tests/trust.py
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 tests/stock_bar.py "$tmp"
python3 tools/sqlite_source.py "$tmp/sqlite"
cc -O1 @tools/sqlite_flags -c "$tmp/sqlite/sqlite3.c" -o "$tmp/sqlite.o"
cc -O1 -Wall -Wextra -Werror -Wno-sign-compare -fsanitize=address,undefined -no-pie -ffunction-sections -Wl,--gc-sections -Itests -Iinclude -I"$tmp/sqlite" tests/toolset.c src/{toolset,integrity,fs_utils}.c "$tmp/sqlite.o" -lm -o "$tmp/toolset-test"
ASAN_OPTIONS=detect_leaks=0 python3 tests/toolset.py "$tmp"
cp -r src include "$tmp/"
cc -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie -Iinclude -Ips4-libjbc tests/system_access.c src/system_access.c -o "$tmp/system-access"
ASAN_OPTIONS=detect_leaks=0 "$tmp/system-access"
cc -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie -Itests -Iinclude -DUPDATE_DIR1=\"$tmp/update1\" -DUPDATE_DIR2=\"$tmp/update2\" tests/update.c src/update_pkg.c -o "$tmp/update-test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/update-test"
cc -O1 -Wall -Wextra -Werror -Iinclude tests/update_version.c -o "$tmp/update-version"
"$tmp/update-version"
cc -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie -ffunction-sections -Wl,--gc-sections -Itests -Iinclude -DUPDATE_DIR1=\"$tmp/stage\" -DUPDATE_DIR2=\"$tmp/stage2\" -DUSB_MOUNT_PREFIX=\"$tmp/usb\" tests/update_download.c src/integrity.c -o "$tmp/download"
ASAN_OPTIONS=detect_leaks=0 "$tmp/download"
sed -i "s|#define BACKUP_DIR .*|#define BACKUP_DIR \"$tmp/out\"|;s/4240000000ULL/8388608ULL/" "$tmp/include/fs_utils.h"
sed -i "s|#define SECONDARY_ARCHIVE .*|#define SECONDARY_ARCHIVE \"$tmp/alternate\"|" "$tmp/include/backup_engine.h"
sed -i "s|#define IMPORT_ROOT .*|#define IMPORT_ROOT \"$tmp/import\"|" "$tmp/include/backup_engine.h"
sed -i 's|#define IMPORT_USB_PREFIX "/mnt/usb"|#define IMPORT_USB_PREFIX "usb_import"|' "$tmp/include/backup_engine.h"
sed -i 's|#define USB_MOUNT_PREFIX "/mnt/usb"|#define USB_MOUNT_PREFIX "usb_mount"|' "$tmp/include/fs_utils.h"
cc -O1 -fsanitize=address,undefined -no-pie -ffunction-sections -Wl,--gc-sections,--wrap=statfs -Itests -I"$tmp/include" tests/engine.c "$tmp"/src/{explorer,fs_utils,backup_engine,stock_reader,sfo_parser,integrity}.c -o "$tmp/test"
cc -O1 -fsanitize=address,undefined -no-pie -Itests -Iinclude tests/phone.c -o "$tmp/phone"
cc -O1 -fsanitize=address,undefined -no-pie -ffunction-sections -Wl,--gc-sections -Itests -Iinclude tests/stat.c -o "$tmp/stat-test"
python3 - "$tmp" <<'PYTEST'
import pathlib,sys
# Bind only an ephemeral loopback port for tests.
t=pathlib.Path(sys.argv[1])
(t/'backup_engine.h').write_text(pathlib.Path('include/backup_engine.h').read_text().replace('/data/PS4IMPORT','exchange'))
(t/'ftp_import.c').write_text(pathlib.Path('src/ftp_import.c').read_text().replace('local_socket(2121)', 'local_socket(atoi(getenv("TEST_PORT")))'))
PYTEST
cc -O1 -fsanitize=address,undefined -no-pie -Itests -Iinclude tests/ftp.c "$tmp/ftp_import.c" -o "$tmp/ftp"
ASAN_OPTIONS=detect_leaks=0 python3 tests/ftp.py "$tmp/ftp"
cd "$tmp"
ASAN_OPTIONS=detect_leaks=0 ./stat-test
ASAN_OPTIONS=detect_leaks=0 ./phone
ASAN_OPTIONS=detect_leaks=0 ./test
python3 - <<'PY'
import hashlib,json,pathlib
sha=lambda b:hashlib.sha256(b).digest()
slots=[p for p in pathlib.Path('out').glob('*/manifest.json') if p.parent.name!='20000101_0101_00']
assert len(slots)==8
found=[m.parent for m in slots if 'DCIM/phone/user' in json.loads(m.read_text()).get('user_source','') and json.loads(m.read_text())['options']['apps']]
assert len(found)==1
assert (found[0]/'user/app/CUSA00222/app.pkg').read_bytes()==b'game'
assert (found[0]/'user/home/02/savedata/CUSA00222/data').read_bytes()==b'save'
assert (found[0]/'user/addcont/CUSA00222/A/file').read_bytes()==b'dlc'
assert not (found[0]/'user/app/CUSA00999').exists()
for m in slots:
    rec=[sha(str(f.relative_to(m.parent)).encode()+bytes(1)+sha(f.read_bytes())) for f in m.parent.rglob('*') if f.is_file() and f!=m]
    assert sha(b''.join(sorted(rec))).hex()==json.loads(m.read_text())['tree_sha256']
print('PASS: independent Python SHA-256 verification')
PY
