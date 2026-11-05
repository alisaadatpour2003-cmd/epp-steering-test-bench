function [valid, decode_status, test_id, packet_sequence, count, samples] = A2_UDP_Decode(u)
%#codegen
% Decode one STM32H743 / Delta ASDA-A2 live UDP datagram, A2UD protocol v1.
%
% INPUT
%   u: uint8 vector, maximum 680 bytes. A fixed 680x1 input is accepted;
%      packets shorter than 680 may be zero-padded because header.count defines
%      the actual payload length and CRC is checked over exactly that payload.
%
% OUTPUT
%   valid          true only if header, length, first-sequence and CRC pass
%   decode_status  0=valid, 1=short header, 2=bad magic, 3=bad version,
%                  4=bad record size, 5=invalid count, 6=short payload,
%                  7=payload CRC mismatch, 8=first sequence mismatch
%   test_id        test identifier from the UDP header
%   packet_sequence UDP packet counter
%   count          number of records in this datagram (normally 20)
%   samples        20x6 double matrix. Use only rows 1:count.
%      Column 1  sample sequence
%      Column 2  time_s (relative to start of test)
%      Column 3  target_next_sync_puu
%      Column 4  actual_puu
%      Column 5  target_relative_deg
%      Column 6  actual_relative_deg
%
% The full 12-field record is decoded internally, but only the six
% plotting channels above are exposed in samples to match the Simulink model.
%
% All integer fields in A2UD v1 are little-endian. The datagram contains a
% 40-byte header and count records of 32 bytes each. Firmware batches up to
% 20 records (680 bytes total). Angle scale: 32,000,000 PUU/output revolution.
% Relative angle origin is the first valid actual position for each test_id.

MAX_RECORDS = 20;
HEADER_BYTES = 40;
RECORD_BYTES = 32;
PUU_PER_OUTPUT_REV = 32000000.0;

valid = false;
decode_status = uint8(0);
test_id = uint32(0);
packet_sequence = uint32(0);
count = uint16(0);
samples = NaN(MAX_RECORDS,6);
records = NaN(MAX_RECORDS,12);

if numel(u) < HEADER_BYTES
    decode_status = uint8(1);
    return;
end

% ASCII magic 'A2UD'.
if u(1) ~= uint8(65) || u(2) ~= uint8(50) || ...
   u(3) ~= uint8(85) || u(4) ~= uint8(68)
    decode_status = uint8(2);
    return;
end

version = read_u16_le(u,5);
record_bytes = read_u16_le(u,7);
if version ~= uint16(1)
    decode_status = uint8(3);
    return;
end
if record_bytes ~= uint16(RECORD_BYTES)
    decode_status = uint8(4);
    return;
end

test_id = read_u32_le(u,21);
packet_sequence = read_u32_le(u,25);
first_sequence = read_u32_le(u,29);
count = read_u16_le(u,33);
expected_crc = read_u32_le(u,37);

if count < uint16(1) || count > uint16(MAX_RECORDS)
    decode_status = uint8(5);
    return;
end

payload_bytes = RECORD_BYTES * double(count);
expected_bytes = HEADER_BYTES + payload_bytes;
if numel(u) < expected_bytes
    decode_status = uint8(6);
    return;
end

computed_crc = crc32_ieee(u,HEADER_BYTES+1,payload_bytes);
if computed_crc ~= expected_crc
    decode_status = uint8(7);
    return;
end

% Decode each 32-byte record after the 40-byte UDP header.
for k = 1:double(count)
    base = HEADER_BYTES + 1 + (k-1)*RECORD_BYTES;
    seq = read_u32_le(u,base);
    time_us = read_u32_le(u,base+4);
    target = read_i32_le(u,base+8);
    actual = read_i32_le(u,base+12);

    records(k,1) = double(seq);
    records(k,2) = double(time_us)/1000000.0;
    records(k,3) = double(target);
    records(k,4) = double(actual);
    records(k,5) = double(read_u16_le(u,base+16));
    records(k,6) = double(read_u16_le(u,base+18));
    records(k,7) = double(read_u16_le(u,base+20));
    records(k,8) = double(read_u16_le(u,base+22));
    records(k,9) = double(read_u32_le(u,base+24));
    records(k,10) = double(read_u32_le(u,base+28));
end

if uint32(records(1,1)) ~= first_sequence
    samples(:,:) = NaN;
    decode_status = uint8(8);
    return;
end

% Reset the relative-angle origin whenever a new test_id arrives.
persistent origin_test_id origin_puu origin_set
if isempty(origin_set)
    origin_set = false;
    origin_test_id = uint32(0);
    origin_puu = int32(0);
end
if ~origin_set || test_id ~= origin_test_id
    origin_test_id = test_id;
    origin_puu = int32(records(1,4));
    origin_set = true;
end

for k = 1:double(count)
    samples(k,1) = records(k,1);
    samples(k,2) = records(k,2);
    samples(k,3) = records(k,3);
    samples(k,4) = records(k,4);
    samples(k,5) = (records(k,3)-double(origin_puu)) * ...
                   (360.0/PUU_PER_OUTPUT_REV);
    samples(k,6) = (records(k,4)-double(origin_puu)) * ...
                   (360.0/PUU_PER_OUTPUT_REV);
end

valid = true;
decode_status = uint8(0);
end

function y = read_u16_le(u,k)
y = bitor(uint16(u(k)),bitshift(uint16(u(k+1)),8));
end

function y = read_u32_le(u,k)
y = bitor(uint32(u(k)),bitshift(uint32(u(k+1)),8));
y = bitor(y,bitshift(uint32(u(k+2)),16));
y = bitor(y,bitshift(uint32(u(k+3)),24));
end

function y = read_i32_le(u,k)
raw = read_u32_le(u,k);
if raw >= uint32(2147483648)
    y = int32(int64(raw)-int64(4294967296));
else
    y = int32(raw);
end
end

function crc = crc32_ieee(u,start_index,nbytes)
% IEEE CRC-32, reflected polynomial 0xEDB88320, zlib-compatible.
crc = uint32(4294967295);
poly = uint32(3988292384);
for n = 0:(nbytes-1)
    crc = bitxor(crc,uint32(u(start_index+n)));
    for b = 1:8
        if bitand(crc,uint32(1)) ~= uint32(0)
            crc = bitxor(bitshift(crc,-1),poly);
        else
            crc = bitshift(crc,-1);
        end
    end
end
crc = bitxor(crc,uint32(4294967295));
end
