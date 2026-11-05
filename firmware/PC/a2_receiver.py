#!/usr/bin/env python3
"""ASDA-A2 live UDP receiver, verified TCP archive receiver and CSV exporter.
Python 3.10+, standard library only. Run --help. No command/control messages.
"""
from __future__ import annotations
import argparse
import csv
import json
import os
from pathlib import Path
import socket
import struct
import tempfile
import threading
import time
import zlib

RECORD = struct.Struct('<IIiiHHHHII')
HEADER = struct.Struct('<4sHH8IiII32s424sI')
FOOTER = struct.Struct('<4sHH14I')
UDP = struct.Struct('<4sHH6IHHI')
TRANSFER = struct.Struct('<4sHH4IQII8s')
ACK = struct.Struct('<4sIQII')
assert (RECORD.size, HEADER.size, FOOTER.size, UDP.size, TRANSFER.size, ACK.size) == (32,512,64,40,48,24)
COLUMNS = ('sequence','time_us','target_next_sync_puu','actual_puu','statusword',
           'error_code','controlword_next_sync','flags','link_events','feedback_sequence')
RECEIVER_BUILD = 'A2UDP-20261018-V2'
UDP_TX_V2_FLAGS = 0x0201


def crc(data: bytes, previous: int = 0) -> int:
    return zlib.crc32(data, previous) & 0xffffffff


def uid_text(uid) -> str:
    return ''.join(f'{x:08X}' for x in uid)


def read_exact(connection, count: int) -> bytes:
    blocks = bytearray()
    while len(blocks) < count:
        chunk = connection.recv(count-len(blocks))
        if not chunk:
            raise ValueError('connection ended before advertised length')
        blocks.extend(chunk)
    return bytes(blocks)


def file_crc(path: Path) -> int:
    value = 0
    with path.open('rb') as f:
        while block := f.read(65536):
            value = crc(block, value)
    return value


def validate_file(path: Path) -> dict:
    size = path.stat().st_size
    if size < HEADER.size + FOOTER.size or (size-576) % RECORD.size:
        raise ValueError('invalid A2L file length')
    with path.open('rb') as f:
        raw = f.read(HEADER.size)
        h = HEADER.unpack(raw)
        if h[:3] != (b'A2LG',1,512) or h[9] != RECORD.size or not h[7]:
            raise ValueError('unsupported file header')
        if crc(raw[:-4]) != h[-1]:
            raise ValueError('file header CRC mismatch')
        count = (size-576)//RECORD.size
        data_crc = 0
        previous_sequence = None
        previous_time = None
        gaps = 0
        for _ in range(0, count, 1024):
            block = f.read(min(1024,count-_)*RECORD.size)
            data_crc = crc(block,data_crc)
            for r in RECORD.iter_unpack(block):
                if previous_sequence is None:
                    gaps += r[0]
                    if r[1] != 0:
                        raise ValueError('first sample time must be zero')
                else:
                    delta = (r[0]-previous_sequence) & 0xffffffff
                    dt = (r[1]-previous_time) & 0xffffffff
                    if not 0 < delta < 0x80000000 or not 0 < dt < 0x80000000:
                        raise ValueError('record sequence/time is not increasing')
                    gaps += delta-1
                previous_sequence, previous_time = r[:2]
        raw_footer = f.read(FOOTER.size)
        t = FOOTER.unpack(raw_footer)
        if t[:3] != (b'A2EN',1,64) or crc(raw_footer[:-4]) != t[-1]:
            raise ValueError('invalid completion footer/CRC')
        if t[3] != h[6] or t[4] != count or t[10] != data_crc or t[11] != h[-1]:
            raise ValueError('footer count/identity/data CRC mismatch')
        if t[5] != (previous_time or 0) or t[7] < gaps:
            raise ValueError('footer duration/drop count mismatch')
    return {'board_uid':uid_text(h[3:6]),'test_id':h[6], 'cycle_us':h[7],
            'requested_ms':h[8], 'counts_per_output_rev':h[10],
            'amplitude_mdeg':h[11], 'sine_period_ms':h[12], 'profile_flags':h[13],
            'motor_id':h[14].split(b'\0',1)[0].decode('utf-8',errors='replace'),
            'records':count,'duration_us':t[5], 'fault':t[6],
            'archive_dropped':t[7], 'live_dropped':t[8], 'link_events':t[9],
            'reason':t[12], 'storage_error_events':t[13], 'storage_attempts':t[14],
            'first_storage_error_stage':t[15], 'header_crc':h[-1], 'records_crc':t[10],
            'bytes':size, 'test_failed':bool(t[6] or t[7] or t[12])}


def decode_udp(packet: bytes):
    if len(packet) < UDP.size:
        raise ValueError('short UDP packet')
    h = UDP.unpack_from(packet)
    count = h[9]
    if h[:3] != (b'A2UD',1,32) or not 1 <= count <= 32 or len(packet) != 40+32*count:
        raise ValueError('invalid UDP header/length')
    payload = packet[40:]
    if crc(payload) != h[11]:
        raise ValueError('UDP payload CRC mismatch')
    rows = list(RECORD.iter_unpack(payload))
    if rows[0][0] != h[8]:
        raise ValueError('UDP first-sequence mismatch')
    return (uid_text(h[3:6]), h[6]), h[7], rows


class LiveTracker:
    """Diagnostic display only. UDP loss does not imply missing SD samples."""
    def __init__(self):
        self.sessions = {}

    def ingest(self, packet: bytes) -> dict:
        key, packet_sequence, rows = decode_udp(packet)
        s = self.sessions.setdefault(key, {'next':None,'gaps':0,'old_packets':0,
                                         'packets':0,'last_print':0.0})
        if s['next'] is not None and (rows[0][0]-s['next']) & 0xffffffff >= 0x80000000:
            s['old_packets'] += 1
        else:
            for row in rows:
                delta = row[0] if s['next'] is None else (row[0]-s['next']) & 0xffffffff
                if delta >= 0x80000000:
                    raise ValueError('UDP record order is invalid')
                s['gaps'] += delta
                s['next'] = (row[0]+1) & 0xffffffff
        s['packets'] += 1
        s.update(key=key, packet_sequence=packet_sequence, latest=rows[-1])
        return s


class LiveCsvRecorder:
    """Persist validated UDP arrivals; gaps/duplicates remain visible by sequence.

    These are live observations, not a CRC-verified complete SD test archive.
    """
    def __init__(self, output: Path):
        self.output = Path(output) / 'live'
        self.sessions = {}

    def write(self, packet: bytes):
        key, packet_sequence, rows = decode_udp(packet)
        if key not in self.sessions:
            directory = self.output/key[0];directory.mkdir(parents=True,exist_ok=True)
            path = directory/f'{key[1]:08X}_{time.time_ns()}.udp.csv'
            f = path.open('x',newline='',encoding='utf-8')
            writer = csv.writer(f);writer.writerow(('receive_time_ns','udp_packet_sequence')+COLUMNS)
            self.sessions[key] = [f,writer,path,0.0]
        f, writer, path, previous = self.sessions[key]
        received = time.time_ns()
        writer.writerows((received,packet_sequence)+row for row in rows)
        now = time.monotonic()
        if now-previous >= 1:
            f.flush();self.sessions[key][3] = now
        return path

    def close(self):
        for f, _, _, _ in self.sessions.values():
            if not f.closed:
                f.flush();os.fsync(f.fileno());f.close()


class UdpDiagnostics:
    """Keep five original rejected datagrams and rate-limit repeated errors.

    This never accepts a packet that failed CRC, and does not change CSV data.
    The V2 marker identifies the sender build; it is not an integrity check.
    """
    def __init__(self, output: Path):
        self.directory = output/'diagnostics'/f'udp_{time.time_ns()}_{os.getpid()}'
        self.errors = 0
        self.saved = 0
        self.last_print = float('-inf')

    def reject(self, packet: bytes, address, error):
        self.errors += 1
        path = None
        save_error = None
        if self.saved < 5:
            try:
                self.directory.mkdir(parents=True, exist_ok=True)
                path = self.directory/f'bad_{self.saved}.bin'
                path.write_bytes(packet)
                self.saved += 1
            except OSError as e:
                save_error = str(e)
        detail = f'bytes={len(packet)}'
        if len(packet) >= UDP.size:
            h = UDP.unpack_from(packet)
            count = h[9]
            actual = crc(packet[40:40+count*h[2]])
            marker = 'V2' if h[10] == UDP_TX_V2_FLAGS else 'unmarked'
            detail += (f' packet={h[7]} first={h[8]} count={count}'
                       f' flags={h[10]:04X} sender={marker}'
                       f' crc-header={h[11]:08X} crc-calculated={actual:08X}')
        now = time.monotonic()
        if path is not None or now-self.last_print >= 1:
            self.last_print = now
            print(f'UDP rejected: {error}; source={address[0]}:{address[1]} '
                  f'{detail} total-rejected={self.errors}'
                  f'{" RAW="+str(path) if path is not None else ""}'
                  f'{" raw-save-error="+save_error if save_error else ""}', flush=True)


def live_loop(bind: str, port: int, stop: threading.Event, output: Path):
    tracker = LiveTracker();recorder = LiveCsvRecorder(output)
    diagnostics = UdpDiagnostics(output)
    try:
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
            s.bind((bind,port));s.settimeout(0.5)
            s.setsockopt(socket.SOL_SOCKET,socket.SO_RCVBUF,2*1024*1024)
            while not stop.is_set():
                try:
                    packet, address = s.recvfrom(2048)
                    item = tracker.ingest(packet)
                    path = recorder.write(packet)
                    now = time.monotonic()
                    if now-item['last_print'] >= 1:
                        item['last_print'] = now
                        r = item['latest']
                        tx_flags = UDP.unpack_from(packet)[10]
                        print(f"LIVE {address[0]} test={item['key'][1]:08X} "
                              f"t={r[1]/1e6:.3f}s next={r[2]} actual={r[3]} "
                              f"SW={r[4]:04X} Err={r[5]:04X} "
                              f"UDP-gap={item['gaps']} old={item['old_packets']} "
                              f"TX-flags={tx_flags:04X} CSV={path}",flush=True)
                except socket.timeout:
                    continue
                except ValueError as e:
                    diagnostics.reject(packet,address,e)
                except OSError as e:
                    print(f'UDP/file error: {e}',flush=True)
    finally:
        recorder.close()


def sync_directory(path: Path):
    if os.name == 'posix':
        fd = os.open(path, os.O_RDONLY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)


def receive_file(connection, output: Path, maximum: int) -> Path:
    raw = read_exact(connection,TRANSFER.size)
    h = TRANSFER.unpack(raw)
    checked = bytearray(raw);checked[36:40] = b'\0'*4
    if h[:3] != (b'A2FT',1,0) or crc(checked) != h[9]:
        raise ValueError('transfer header/version/CRC mismatch')
    length, advertised_crc = h[7:9]
    if not 576 <= length <= maximum or (length-576) % 32:
        raise ValueError('advertised file length exceeds allowed range')
    directory = output/uid_text(h[3:6]);directory.mkdir(parents=True,exist_ok=True)
    fd,name = tempfile.mkstemp(prefix='.receiving-',suffix='.part',dir=directory)
    temporary = Path(name)
    actual_crc = 0
    try:
        with os.fdopen(fd,'wb') as f:
            remaining = length
            while remaining:
                block = connection.recv(min(65536,remaining))
                if not block:
                    raise ValueError('incomplete file; no ACK sent')
                f.write(block);remaining -= len(block);actual_crc = crc(block,actual_crc)
            f.flush();os.fsync(f.fileno())
        if actual_crc != advertised_crc:
            raise ValueError('whole-file CRC mismatch')
        info = validate_file(temporary)
        if info['board_uid'] != uid_text(h[3:6]) or info['test_id'] != h[6]:
            raise ValueError('file identity differs from transfer header')
        final = directory/f'{h[6]:08X}_{advertised_crc:08X}.A2L'
        if final.exists():
            if final.stat().st_size != length or file_crc(final) != advertised_crc:
                raise ValueError('archive name collision; existing file preserved')
            temporary.unlink()
        else:
            os.replace(temporary,final)
        sync_directory(directory)
        # A duplicate upload is ACKed too: the first ACK might have been lost.
        connection.sendall(ACK.pack(b'A2OK',h[6],length,actual_crc,0))
        print('SAVED '+str(final)+' '+json.dumps(info,ensure_ascii=False),flush=True)
        return final
    finally:
        temporary.unlink(missing_ok=True)


def serve(args):
    output = Path(args.output);output.mkdir(parents=True,exist_ok=True)
    print(f'RECEIVER BUILD={RECEIVER_BUILD}; expected sender TX-flags=0201',flush=True)
    stop = threading.Event()
    thread = threading.Thread(target=live_loop,args=(args.bind,args.udp_port,stop,output),daemon=True)
    thread.start()
    print(f'UDP :{args.udp_port}; TCP :{args.tcp_port}; archives: {output.resolve()}',flush=True)
    try:
        with socket.socket(socket.AF_INET,socket.SOCK_STREAM) as s:
            s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
            s.bind((args.bind,args.tcp_port));s.listen(5);s.settimeout(0.5)
            while True:
                try:
                    connection,address = s.accept()
                except socket.timeout:
                    continue
                with connection:
                    connection.settimeout(10)
                    try:
                        receive_file(connection,output,args.max_file_mb*1000000)
                    except (OSError,ValueError) as e:
                        print(f'TCP {address[0]} rejected: {e}; no success ACK',flush=True)
    except KeyboardInterrupt:
        pass
    finally:
        stop.set();thread.join(timeout=2)


def export_csv(source: Path, destination: Path):
    info = validate_file(source)
    if source.resolve() == destination.resolve():
        raise ValueError('CSV destination must differ from the binary source')
    with source.open('rb') as f,destination.open('w',newline='',encoding='utf-8') as out:
        f.seek(HEADER.size)
        writer = csv.writer(out);writer.writerow(COLUMNS)
        remaining = info['records']
        while remaining:
            count = min(1024,remaining)
            writer.writerows(RECORD.iter_unpack(f.read(count*RECORD.size)))
            remaining -= count
    print(json.dumps(info,ensure_ascii=False,indent=2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command',required=True)
    p = commands.add_parser('serve',help='receive live UDP and complete TCP files')
    p.add_argument('--bind',default='0.0.0.0');p.add_argument('--udp-port',type=int,default=5500)
    p.add_argument('--tcp-port',type=int,default=5501);p.add_argument('--output',default='a2_tests')
    p.add_argument('--max-file-mb',type=int,default=2048)
    p = commands.add_parser('inspect',help='validate and describe an A2L file')
    p.add_argument('file',type=Path)
    p = commands.add_parser('csv',help='validate and convert A2L samples to CSV')
    p.add_argument('file',type=Path);p.add_argument('output',type=Path)
    args = parser.parse_args()
    if args.command == 'serve':
        serve(args)
    elif args.command == 'inspect':
        print(json.dumps(validate_file(args.file),ensure_ascii=False,indent=2))
    else:
        export_csv(args.file,args.output)


if __name__ == '__main__':
    main()
