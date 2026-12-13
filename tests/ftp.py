import os, tempfile, pathlib
import socket, subprocess, sys
from contextlib import contextmanager

@contextmanager
def listener():
    with socket.socket() as s:
        s.settimeout(4)
        s.bind(('127.0.0.1',0))
        s.listen()
        yield s

def serve(conn,mode):
    conn.settimeout(3)
    with conn.makefile('rb') as f:
        def reply(s):
            conn.sendall((s+'\r\n').encode())
        def expect(s):
            assert f.readline()==(s+'\r\n').encode()
        reply('220-hello')
        reply('220 ready')
        expect('USER anonymous')
        reply('331 password')
        expect('PASS anonymous@localhost')
        if mode=='login':
            return reply('530 denied')
        reply('230 accepted')
        expect('CWD exchange')
        if mode=='folder':
            return reply('550 missing')
        reply('250 ok')
        if mode.startswith('copy'):
            expect('TYPE I')
            reply('200 binary')
            expect('PASV')
            with listener() as data:
                port=data.getsockname()[1]
                reply(f'227 (127,0,0,1,{port//256},{port%256})')
                with data.accept()[0] as out:
                    expect('RETR my file.bin')
                    reply('150 data')
                    try:
                        out.sendall({'copy-short':payload[:-1], 'copy-wrong':b'!'+payload[1:],
                                     'copy-long':payload+b'!', 'copy-empty':b''}.get(mode,payload))
                    except (BrokenPipeError,ConnectionResetError):
                        pass
                try:
                    reply('426 failed' if mode=='copy-abort' else '226 ok')
                except (BrokenPipeError,ConnectionResetError):
                    pass
                return
        for cmd in ['NLST','LIST']:
            expect('PASV')
            with listener() as data:
                port=data.getsockname()[1]
                reply(f'227 (192,0,2,1,{port//256},{port%256})')
                with data.accept()[0] as out:
                    expect(cmd)
                    if mode=='list' and cmd=='NLST':
                        reply('502 unsupported')
                        continue
                    reply('150 data')
                    if mode=='large':
                        out.sendall(b'x'*600+b'\n'+b'f\n'*300)
                    elif mode!='empty':
                        out.sendall(b'user\r')
                        out.sendall(b'\nmy files')
                return reply('426 incomplete' if mode=='abort' else '226 done')

with listener() as srv:
    os.environ["TEST_PORT"]=str(srv.getsockname()[1])
    for mode in ['simple','login','folder','list','large','empty','abort']:
        with subprocess.Popen([sys.argv[1]],stdout=subprocess.PIPE) as p:
            with srv.accept()[0] as conn:
                serve(conn,mode)
            lines=p.communicate(timeout=6)[0].decode().splitlines()
            assert p.returncode==0
            if mode in ['login','folder','abort']:
                assert lines[0].startswith('0 0 ') and dict(login='530',folder='550',abort='426')[mode] in lines[0]
            elif mode=='large':
                assert lines[0].startswith('1 256 1 ')
            elif mode=='empty':
                assert lines[0].startswith('1 0 0 ')
            else:
                assert lines[0].startswith('1 2 0 '+str(int(mode=='list'))) and lines[1:]==['user','my files']
print('PASS: FTP import listing, fallback, limits and failure handling')

with tempfile.TemporaryDirectory() as work, listener() as srv:
    env=dict(os.environ,TEST_PORT=str(srv.getsockname()[1]))
    root=pathlib.Path(work)/'exchange'
    root.mkdir()
    original=root/'my file.bin'
    payload=bytes(range(256))*1025
    original.write_bytes(payload)
    (root/'link').symlink_to(original)
    (root/'FTP_0001').mkdir()
    (root/'FTP_0001'/'my file.bin').write_bytes(b'old')
    for name in ['../bad','link','FTP_0001','a\rb','missing','my file.bin']:
        e=dict(env,LOW_SPACE='1') if name=='my file.bin' else env
        assert subprocess.check_output([sys.argv[1],name],cwd=work,env=e,timeout=4).startswith(b'0 ')
    for mode in ['copy-short','copy-wrong','copy-long','copy-abort','copy-cancel','copy','copy-details','copy-empty']:
        e=env.copy()
        name=original.name
        if mode=='copy-cancel':
            e['CANCEL']='yes'
        if mode=='copy-details':
            e['DETAILS']='yes'
            name='-rw-r--r-- 1 user group 262400 Jan 11 12:00 '+name
        if mode=='copy-empty':
            original.write_bytes(b'')
        with subprocess.Popen([sys.argv[1],name],cwd=work,env=e,stdout=subprocess.PIPE) as p:
            with srv.accept()[0] as conn:
                serve(conn,mode)
            output=p.communicate(timeout=6)[0]
            assert p.returncode==0
        assert (root/'FTP_0001'/'my file.bin').read_bytes()==b'old'
        assert not list(root.rglob('.partial'))
        if mode in ['copy','copy-details','copy-empty']:
            assert output.startswith(b'1 '),output
            assert (root/'FTP_0002'/original.name).read_bytes()==original.read_bytes()
            (root/'FTP_0002'/original.name).unlink()
            (root/'FTP_0002').rmdir()
        else:
            assert output.startswith(b'0 ') and not (root/'FTP_0002').exists()
print('PASS: FTP binary copy, cancellation, mismatch, interruption, empty files, no overwrite')
