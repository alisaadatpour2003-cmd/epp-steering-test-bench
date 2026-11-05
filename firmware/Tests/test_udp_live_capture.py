#!/usr/bin/env python3
"""Real local UDP socket -> production live loop -> persisted CSV."""
from pathlib import Path
import contextlib,csv,importlib.util,io,socket,tempfile,threading,time
ROOT=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('receiver',ROOT/'PC/a2_receiver.py');r=importlib.util.module_from_spec(spec);spec.loader.exec_module(r)
with tempfile.TemporaryDirectory(prefix='a2-udp-persist-') as tmp:
 out=Path(tmp);stop=threading.Event()
 with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as probe:
  probe.bind(('127.0.0.1',0));port=probe.getsockname()[1]
 with contextlib.redirect_stdout(io.StringIO()):
  worker=threading.Thread(target=r.live_loop,args=('127.0.0.1',port,stop,out));worker.start();time.sleep(.05)
  with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as sender:
   for packet in range(30):
    rows=b''.join(r.RECORD.pack(i,i*1000,i*10,i*10-4,0x5607,0,15,9,0,i+1) for i in range(packet*20,(packet+1)*20))
    wire=r.UDP.pack(b'A2UD',1,32,1,2,3,7,packet,packet*20,20,0,r.crc(rows))+rows
    sender.sendto(wire,('127.0.0.1',port));time.sleep(.002)
   # Corrupt UDP is not appended as a motor sample.
   sender.sendto(wire[:-1]+bytes([wire[-1]^1]),('127.0.0.1',port))
  time.sleep(.05);stop.set();worker.join(2);assert not worker.is_alive()
 files=list(out.rglob('*.udp.csv'));assert len(files)==1
 with files[0].open() as f:
  rows=list(csv.reader(f));assert len(rows)==601
  assert rows[0][2:]==list(r.COLUMNS)
  assert [int(x[2]) for x in rows[1:]]==list(range(600))
 print('PASS real local UDP: 30 datagrams, 600 samples persisted with timestamps; corrupt packet rejected; orderly flush/close')
