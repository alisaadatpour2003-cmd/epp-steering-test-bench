"""Exercise the production decoder with offline, deterministic demo data."""
import csv
from pathlib import Path
import struct
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "firmware" / "PC"))
import a2_receiver as receiver


UID = (1, 2, 3)
TEST_ID = 7
SAMPLE_US = 1_000


def set_crc(raw: bytes) -> bytes:
    return raw[:-4] + struct.pack("<I", receiver.crc(raw[:-4]))


def demo_rows() -> bytes:
    return b"".join(
        receiver.RECORD.pack(i, i * SAMPLE_US, i * 120, i * 115, 0x5607, 0, 15, 9, 0, i)
        for i in range(3)
    )


def demo_datagram(records: bytes) -> bytes:
    count = len(records) // receiver.RECORD.size
    header = receiver.UDP.pack(
        b"A2UD", 1, receiver.RECORD.size, *UID, TEST_ID, 0, 0, count, 0, receiver.crc(records)
    )
    return header + records


def demo_archive(records: bytes) -> bytes:
    count = len(records) // receiver.RECORD.size
    header = set_crc(receiver.HEADER.pack(
        b"A2LG", 1, receiver.HEADER.size, *UID, TEST_ID, SAMPLE_US, 3,
        receiver.RECORD.size, 32_000_000, 30_000, 10_000, 0, b"SYNTHETIC-DEMO", b"", 0,
    ))
    footer = set_crc(receiver.FOOTER.pack(
        b"A2EN", 1, receiver.FOOTER.size, TEST_ID, count, (count - 1) * SAMPLE_US,
        0, 0, 0, 0, receiver.crc(records), receiver.HEADER.unpack(header)[-1],
        0, 0, 1, 0, 0,
    ))
    return header + records + footer


def expect_crc_rejection(operation, expected_message: str) -> None:
    try:
        operation()
    except ValueError as error:
        if str(error) != expected_message:
            raise
    else:
        raise AssertionError("Corruption was unexpectedly accepted")


def main() -> None:
    records = demo_rows()
    datagram = demo_datagram(records)
    key, packet_sequence, decoded = receiver.decode_udp(datagram)
    assert key[1] == TEST_ID and packet_sequence == 0
    assert [row[0] for row in decoded] == [0, 1, 2]
    corrupted = datagram[:-1] + bytes([datagram[-1] ^ 1])
    expect_crc_rejection(lambda: receiver.decode_udp(corrupted), "UDP payload CRC mismatch")

    with tempfile.TemporaryDirectory(prefix="epp-offline-demo-") as directory:
        root = Path(directory)
        archive = root / "synthetic.A2L"
        archive.write_bytes(demo_archive(records))
        summary = receiver.validate_file(archive)
        assert summary["records"] == 3 and not summary["test_failed"]
        output = root / "synthetic.csv"
        receiver.export_csv(archive, output)
        with output.open(encoding="utf-8", newline="") as stream:
            assert len(list(csv.DictReader(stream))) == 3

        corrupted_archive = bytearray(archive.read_bytes())
        corrupted_archive[receiver.HEADER.size + 8] ^= 1
        archive.write_bytes(corrupted_archive)
        expect_crc_rejection(lambda: receiver.validate_file(archive), "footer count/identity/data CRC mismatch")

    print("Validated 3 synthetic records, two CRC rejection paths and CSV export")


if __name__ == "__main__":
    main()

