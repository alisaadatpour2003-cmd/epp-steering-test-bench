#!/usr/bin/env python3
"""Host regression for borrowed socket payloads and TX cache ranges.

Compiles the actual lwIP sendto buffer preparation branch and the actual
driver cache helper, with allocator/CMSIS stubs. Deferred DMA is simulated:
the application buffer is overwritten before the retained packet is read.
This does not emulate physical cache hardware or measure MCU timing.
"""
import ctypes as C
import importlib.util
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
opts = (ROOT/'LWIP/Target/lwipopts.h').read_text()
mode = int(re.search(r'^#define LWIP_NETIF_TX_SINGLE_PBUF\s+(\d+)', opts, re.M)[1])
assert mode == 1
sockets = (ROOT/'Middlewares/Third_Party/LwIP/src/api/sockets.c').read_text()
branch = sockets.split('/* make the buffer point to the data that should be sent */', 1)[1]
branch = branch.split('#endif /* LWIP_NETIF_TX_SINGLE_PBUF */', 1)[0]
branch += '#endif /* LWIP_NETIF_TX_SINGLE_PBUF */\n'
eth = (ROOT/'LWIP/Target/ethernetif.c').read_text()
helper = eth.split('static void a2_eth_clean_tx(', 1)[1]
helper = 'static void a2_eth_clean_tx(' + helper.split('\nstatic err_t low_level_output', 1)[0]
output = eth.split('static err_t low_level_output(struct netif *netif, struct pbuf *p)\n{', 1)[1]
output = output.split('\n/**', 1)[0]
assert output.index('a2_eth_clean_tx(q->payload, q->len)') < output.index('HAL_ETH_Transmit_IT(')
assert output.index('__DSB();') < output.index('HAL_ETH_Transmit_IT(')
crc = (ROOT/'Core/Src/a2_log_format.c').read_text().split('uint32_t A2_LogCrc32(', 1)[1]
crc = 'uint32_t A2_LogCrc32(' + crc
prefix = r'''
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define LWIP_CHECKSUM_ON_COPY 0
#define ERR_OK 0
#define ERR_MEM -1
#define MEMCPY memcpy
struct pbuf {void *payload;};
struct netbuf {struct pbuf *p;};
static struct pbuf retained;
static uint8_t owned[1536];
static void *netbuf_alloc(struct netbuf *b, unsigned n) {
 if(n>sizeof owned)return NULL;
 retained.payload=owned;b->p=&retained;return owned;
}
static int netbuf_ref(struct netbuf *b,const void *p,unsigned n) {
 (void)n;retained.payload=(void *)p;b->p=&retained;return 0;
}
int prepare(const void *data,unsigned short_size) {
 struct netbuf buf={0};int err;
'''
suffix = r'''
 return err;
}
void deferred_dma_read(void *out,unsigned n) {memcpy(out,retained.payload,n);}
struct scb_t {uint32_t CCR;};
static struct scb_t scb;
#define SCB (&scb)
#define SCB_CCR_DC_Msk 1u
static uintptr_t clean_start;
static int32_t clean_size;
static unsigned clean_calls;
static void SCB_CleanDCache_by_Addr(uint32_t *p,int32_t n) {
 clean_start=(uintptr_t)p;clean_size=n;++clean_calls;
}
'''
after = r'''
void check_range(uintptr_t address,uint32_t length,unsigned enabled) {
 clean_calls=0;clean_size=0;clean_start=0;scb.CCR=enabled;
 a2_eth_clean_tx((void *)address,length);
}
uintptr_t start(void){return clean_start;}
int size(void){return clean_size;}
unsigned calls(void){return clean_calls;}
'''
spec = importlib.util.spec_from_file_location('receiver', ROOT/'PC/a2_receiver.py')
r = importlib.util.module_from_spec(spec);spec.loader.exec_module(r)
with tempfile.TemporaryDirectory(prefix='a2-udp-owned-') as tmp:
    libs = []
    for setting in (0, mode):
        src = Path(tmp)/f'probe{setting}.c'
        src.write_text(f'#define LWIP_NETIF_TX_SINGLE_PBUF {setting}\n' + prefix + branch + suffix + helper + after + crc)
        lib = src.with_suffix('.so')
        subprocess.run(['gcc','-std=c11','-shared','-fPIC','-O2',str(src),'-o',str(lib)], check=True)
        dll = C.CDLL(str(lib));libs.append(dll)
        dll.prepare.argtypes = [C.c_void_p,C.c_uint]
        dll.deferred_dma_read.argtypes = [C.c_void_p,C.c_uint]
        dll.A2_LogCrc32.argtypes = [C.c_uint32,C.c_void_p,C.c_size_t]
        dll.A2_LogCrc32.restype = C.c_uint32
        dll.check_range.argtypes = [C.c_size_t,C.c_uint32,C.c_uint]
        dll.start.restype = C.c_size_t
    bad, fixed = libs
    rejected = accepted = 0
    for packet in range(100):
        for count in range(1,21):
            rows = b''.join(r.RECORD.pack(packet*20+k,k*1000,-packet*12345+k,-packet*12345+k-4,0x5607,0,15,9,0,k+1) for k in range(count))
            raw = C.create_string_buffer(rows)
            c_crc = fixed.A2_LogCrc32(0,raw,len(rows))
            assert c_crc == r.crc(rows)
            wire = r.UDP.pack(b'A2UD',1,32,1,2,3,9,packet,packet*20,count,0,c_crc) + rows
            for setting, dll in enumerate(libs):
                app = C.create_string_buffer(wire)
                assert dll.prepare(app,len(wire)) == 0
                # The sender may immediately begin building the next packet.
                C.memset(app,0,len(wire))
                received = C.create_string_buffer(len(wire))
                dll.deferred_dma_read(received,len(wire))
                if setting == 0:
                    assert received.raw != wire;rejected += 1
                else:
                    assert received.raw == wire
                    key, seq, values = r.decode_udp(received.raw)
                    assert seq == packet and len(values) == count
                    accepted += 1
    for offset in range(32):
        for length in (0,1,31,32,33,40,640,680,1500):
            address = 0x24001000 + offset
            fixed.check_range(address,length,1)
            if length:
                assert fixed.calls() == 1
                assert fixed.start() == address & ~31
                assert fixed.size() == ((address+length+31)&~31)-(address&~31)
            else:
                assert fixed.calls() == 0
            fixed.check_range(address,length,0)
            assert fixed.calls() == 0
    print(f'PASS: old borrowed-buffer path reproduced corruption in {rejected} cases; fixed copy path retained {accepted} valid packets after immediate application reuse.')
    print('PASS: production C CRC matches Python; counts 1..20; all 32 cache alignments, zero length and disabled cache; clean/barrier precede DMA submission.')
