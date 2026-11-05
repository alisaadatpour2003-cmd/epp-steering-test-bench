#!/usr/bin/env python3
"""Exercise the V2 transmit path with a HAL that reads buffers after return."""

import os
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
DRIVER = (ROOT / "LWIP/Target/ethernetif.c").read_text(encoding="utf-8")


def driver_function(signature):
    start = DRIVER.index(signature)
    return DRIVER[start:DRIVER.index("\n}", start) + 2]


MOCK_HAL = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ERR_OK, ERR_MEM = -1, ERR_IF = -2, ERR_BUF = -3 };
enum { HAL_OK, HAL_ERROR, HAL_ETH_ERROR_BUSY };
enum { ETH_TX_DESC_CNT = 4, ETHIF_TX_TIMEOUT = 10 };
enum { PBUF_RAW, PBUF_RAM };
enum { ETH_TX_PACKETS_FEATURES_CSUM = 1, ETH_TX_PACKETS_FEATURES_CRCPAD = 2 };
enum { ETH_CHECKSUM_IPHDR_PAYLOAD_INSERT_PHDR_CALC = 3, ETH_CRC_PAD_INSERT = 4 };
typedef int err_t;
struct netif { int unused; };
struct pbuf {
    struct pbuf *next;
    void *payload;
    uint16_t len, tot_len;
    bool allocated;
};
typedef struct ETH_BufferTypeDef {
    uint8_t *buffer;
    uint32_t len;
    struct ETH_BufferTypeDef *next;
} ETH_BufferTypeDef;
typedef struct {
    uint32_t Attributes, ChecksumCtrl, CRCPadCtrl, Length;
    ETH_BufferTypeDef *TxBuffer;
    void *pData;
} ETH_TxPacketConfig;

static struct { uint32_t CCR; } scb;
#define SCB (&scb)
#define SCB_CCR_DC_Msk (1U << 16)
static int heth, TxPktSemaphore;
static uintptr_t clean_start, clean_end;
static bool barrier, fail_allocation, fail_submit, always_busy, complete;
static uint32_t tick, hal_error, busy_attempts, outstanding, submissions;
static struct pbuf *queued;
static uint8_t *dma_buffer;
static size_t dma_length;

static void SCB_CleanDCache_by_Addr(uint32_t *address, int32_t size)
{
    assert((uintptr_t)address % 32 == 0 && size > 0 && size % 32 == 0);
    clean_start = (uintptr_t)address;
    clean_end = clean_start + (uint32_t)size;
}

static void __DSB(void) { barrier = true; }
static uint32_t HAL_GetTick(void) { return tick; }
static uint32_t HAL_ETH_GetError(int *handle) { assert(handle == &heth); return hal_error; }

static void osSemaphoreAcquire(int semaphore, uint32_t timeout)
{
    assert(semaphore == TxPktSemaphore);
    tick += timeout;
}

static struct pbuf *pbuf_clone(int layer, int type, const struct pbuf *input)
{
    assert(layer == PBUF_RAW && type == PBUF_RAM);
    if (fail_allocation) return NULL;
    struct pbuf *copy = calloc(1, sizeof *copy);
    assert(copy != NULL);
    copy->payload = malloc(input->tot_len);
    assert(copy->payload != NULL);
    copy->len = copy->tot_len = input->tot_len;
    copy->allocated = true;
    size_t offset = 0;
    for (const struct pbuf *part = input; part; part = part->next) {
        assert(offset + part->len <= copy->len);
        memcpy((uint8_t *)copy->payload + offset, part->payload, part->len);
        offset += part->len;
    }
    assert(offset == copy->len);
    ++outstanding;
    return copy;
}

static void pbuf_free(struct pbuf *packet)
{
    assert(packet->allocated && outstanding > 0);
    --outstanding;
    free(packet->payload);
    free(packet);
}

void HAL_ETH_TxFreeCallback(uint32_t *data);

static void HAL_ETH_ReleaseTxPacket(int *handle)
{
    assert(handle == &heth);
    if (complete) {
        assert(queued != NULL);
        HAL_ETH_TxFreeCallback((uint32_t *)queued);
        queued = NULL;
        complete = false;
    }
}

static int HAL_ETH_Transmit_IT(int *handle, ETH_TxPacketConfig *cfg)
{
    assert(handle == &heth && barrier && outstanding > 0);
    assert(cfg->TxBuffer->next == NULL);
    assert(cfg->Length == cfg->TxBuffer->len);
    if (scb.CCR & SCB_CCR_DC_Msk) {
        uintptr_t start = (uintptr_t)cfg->TxBuffer->buffer;
        assert(clean_start <= start && clean_end >= start + cfg->Length);
    } else {
        assert(clean_start == 0 && clean_end == 0);
    }
    if (fail_submit || always_busy || busy_attempts > 0) {
        hal_error = fail_submit ? 0 : HAL_ETH_ERROR_BUSY;
        if (busy_attempts > 0) --busy_attempts;
        return HAL_ERROR;
    }
    assert(queued == NULL);
    queued = cfg->pData;
    dma_buffer = cfg->TxBuffer->buffer;
    dma_length = cfg->Length;
    ++submissions;
    return HAL_OK;
}
"""


EXERCISE = r"""
int main(void)
{
    uint8_t input[680], expected[680];
    struct netif netif = {0};
    struct pbuf tail = { .payload = input + 283, .len = 397, .tot_len = 397 };
    struct pbuf head = { .payload = input, .len = 680, .tot_len = 680 };

    for (unsigned i = 0; i < 8000; ++i) {
        for (size_t j = 0; j < sizeof input; ++j)
            input[j] = (uint8_t)(i + j * 17U);
        memcpy(expected, input, sizeof expected);
        head.next = i % 2 ? &tail : NULL;
        head.len = head.next ? 283 : 680;
        scb.CCR = i % 4 ? SCB_CCR_DC_Msk : 0;
        clean_start = clean_end = 0;
        barrier = false;
        busy_attempts = i % 7 == 0 ? 2 : 0;
        assert(low_level_output(&netif, &head) == ERR_OK);
        assert(outstanding == 1 && queued != &head && queued != &tail);
        memset(input, 0xA5, sizeof input);
        assert(dma_length == sizeof expected);
        assert(memcmp(dma_buffer, expected, dma_length) == 0);
        complete = true;
        HAL_ETH_ReleaseTxPacket(&heth);
        assert(outstanding == 0 && queued == NULL);
    }

    fail_allocation = true;
    assert(low_level_output(&netif, &head) == ERR_MEM && outstanding == 0);
    fail_allocation = false;
    fail_submit = true;
    assert(low_level_output(&netif, &head) == ERR_IF && outstanding == 0);
    fail_submit = false;
    always_busy = true;
    uint32_t start = tick;
    assert(low_level_output(&netif, &head) == ERR_MEM && outstanding == 0);
    assert(tick - start >= 100 && tick - start <= 100 + ETHIF_TX_TIMEOUT);
    assert(submissions == 8000 && queued == NULL);
    puts("PASS V2 driver: 8000 deferred reads, split input, cache/barrier ordering, busy retry and failure cleanup");
    return 0;
}
"""


def main():
    functions = [
        driver_function("static void a2_eth_clean_tx("),
        driver_function("static err_t low_level_output(struct netif *netif, struct pbuf *p)"),
        driver_function("void HAL_ETH_TxFreeCallback(uint32_t * buff)"),
    ]
    with tempfile.TemporaryDirectory(prefix="a2-v2-eth-") as directory:
        source = Path(directory) / "test.c"
        binary = Path(directory) / "test"
        source.write_text("\n\n".join([MOCK_HAL, *functions, EXERCISE]), encoding="utf-8")
        subprocess.run(
            [os.environ.get("CC", "gcc"), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
             str(source), "-o", str(binary)],
            check=True,
        )
        subprocess.run([str(binary)], check=True, timeout=15)


if __name__ == "__main__":
    main()
