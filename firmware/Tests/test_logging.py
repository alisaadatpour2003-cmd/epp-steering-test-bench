#!/usr/bin/env python3
"""Real FatFs on sparse virtual media, C ABI, UDP and fragmented TCP tests."""
from pathlib import Path
import contextlib, importlib.util, io, os, shutil, socket, subprocess, sys, tempfile, threading
ROOT=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('a2_receiver',ROOT/'PC/a2_receiver.py')
r=importlib.util.module_from_spec(spec);spec.loader.exec_module(r)

def rejected(call):
    try:call()
    except ValueError:return
    raise AssertionError('corrupt input was accepted')

with tempfile.TemporaryDirectory(prefix='a2-logger-test-') as d:
    temporary=Path(d);fat=temporary/'fatfs';fat.mkdir()
    for name in ['ff.c','ff.h','ffconf.h','diskio.h','ffunicode.c']:
        shutil.copy2(ROOT/'Middlewares/Third_Party/FatFs/src'/name,fat/name)
    p=fat/'ffconf.h';s=p.read_text();s=s.replace('#define FF_USE_MKFS\t\t0','#define FF_USE_MKFS\t\t1');p.write_text(s)
    assert '#define FF_USE_MKFS\t\t1' in s
    binary=temporary/'storage-test'
    subprocess.run([os.environ.get('CC','gcc'),'-std=c11','-O2','-Wall','-Wextra','-pthread',
        '-I'+str(fat),'-I'+str(ROOT/'Core/Inc'),str(ROOT/'Tests/test_log_storage.c'),
        str(ROOT/'Core/Src/a2_log_format.c'),str(fat/'ff.c'),str(fat/'ffunicode.c'),'-o',str(binary)],check=True)
    subprocess.run([str(binary),d],check=True,timeout=60)
    fixture=temporary/'fixture.A2L';data=fixture.read_bytes();header=(temporary/'transfer.bin').read_bytes()
    info=r.validate_file(fixture)
    assert info['records']==300001 and info['cycle_us']==1000 and not info['test_failed']
    assert info['counts_per_output_rev']==32000000 and info['duration_us']==300000000
    assert r.decode_udp((temporary/'udp.bin').read_bytes())[2][0][0]==300000
    corrupt=bytearray(data);corrupt[600]^=1;bad=temporary/'bad.A2L';bad.write_bytes(corrupt)
    rejected(lambda:r.validate_file(bad))
    bad.write_bytes(data[:-1]);rejected(lambda:r.validate_file(bad))
    t=r.LiveTracker()
    def udp(first,count=20):
        rows=b''.join(r.RECORD.pack(i,i*1000,0,0,0x5607,0,15,9,0,i) for i in range(first,first+count))
        return r.UDP.pack(b'A2UD',1,32,1,2,3,4,first//20,first,count,0,r.crc(rows))+rows
    assert t.ingest(udp(0))['gaps']==0
    assert t.ingest(udp(40))['gaps']==20
    assert t.ingest(udp(20))['old_packets']==1
    corrupt=bytearray(udp(60));corrupt[-1]^=1;rejected(lambda:r.decode_udp(corrupt))
    dest=temporary/'received'
    def transfer(payload,wire_header=header,expect=True,cut=False):
        listener=socket.socket(socket.AF_INET,socket.SOCK_STREAM)
        listener.bind(('127.0.0.1',0));listener.listen(1)
        a=socket.create_connection(listener.getsockname(),timeout=5)
        b,_=listener.accept();listener.close();b.settimeout(5);results=[]
        def server():
            try:
                with contextlib.redirect_stdout(io.StringIO()):
                    results.append(r.receive_file(b,dest,20000000))
            except (ValueError,OSError) as e:results.append(e)
            finally:b.close()
        worker=threading.Thread(target=server);worker.start()
        with a:
            try:
                for offset in range(0,len(wire_header),3):a.sendall(wire_header[offset:offset+3])
                for offset in range(0,len(payload),997):a.sendall(payload[offset:offset+997])
                a.shutdown(socket.SHUT_WR)
                ack=r.read_exact(a,24) if expect else a.recv(24)
                if expect:assert r.ACK.unpack(ack)==(b'A2OK',1,len(data),r.crc(data),0)
                else:assert not ack
            except (BrokenPipeError,ConnectionResetError):assert not expect
        worker.join(10);assert not worker.is_alive()
        assert len(results)==1 and isinstance(results[0],Path if expect else Exception)
        assert not list(dest.rglob('*.part'))
        return results[0]
    saved=transfer(data);assert saved.read_bytes()==data
    assert transfer(data)==saved and len(list(dest.rglob('*.A2L')))==1
    transfer(data[:1000],expect=False)
    corrupt=bytearray(data);corrupt[650]^=1;transfer(corrupt,expect=False)
    corrupt_header=bytearray(header);corrupt_header[7]^=1;transfer(data[:1000],bytes(corrupt_header),expect=False)
    csv=temporary/'small.csv'
    # Full fixture conversion exercises streaming; no third-party Python dependency.
    with contextlib.redirect_stdout(io.StringIO()):r.export_csv(fixture,csv)
    with csv.open() as f:assert sum(1 for _ in f)==300002
    print('PASS C/Python ABI, 5-min file CRC, UDP gap/reorder/corruption, fragmented TCP, duplicate retry, interrupted/corrupt upload, CSV')
