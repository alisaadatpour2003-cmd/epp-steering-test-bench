
function [valid, decode_status, test_id, packet_sequence, count, samples] = A2_UDP_Decode(u)
%#codegen
% STM32H743 / Delta ASDA-A2 UDP decoder
% Protocol: A2UD version 1
%
% INPUT:
%   u: uint8 vector, maximum 680 bytes
%
% OUTPUT:
%   valid           1 if packet is valid
%   decode_status   0=OK
%                   1=short header
%                   2=bad magic
%                   3=bad version
%                   4=bad record size
%                   5=invalid count
%                   6=short payload
%                   7=CRC mismatch
%                   8=sequence mismatch
%   test_id         Test identifier
%   packet_sequence UDP packet counter
%   count           Number of records
%   samples         Fixed-size 20x6 double matrix
%
% samples columns:
%   1 = sample sequence
%   2 = time in seconds
%   3 = target position in PUU
%   4 = actual position in PUU
%   5 = target angle relative to origin, degrees
%   6 = actual angle relative to origin, degrees
%
% All multibyte values are little-endian.
% Header = 40 bytes
% Record = 32 bytes
% Maximum records = 20
% 32,000,000 PUU = 360 output-shaft degrees

MAX_RECORDS = 20;
HEADER_BYTES = 40;
RECORD_BYTES = 32;
PUU_PER_OUTPUT_REV = 32000000.0;

% Fixed-size outputs for Simulink code generation
valid = false;
decode_status = uint8(0);
test_id = uint32(0);
packet_sequence = uint32(0);
count = uint16(0);

samples = NaN(MAX_RECORDS, 5);
records = zeros(MAX_RECORDS, 10);

% ---------------------------------------------------------
% 1. Check header length
% ---------------------------------------------------------
if numel(u) < HEADER_BYTES
    decode_status = uint8(1);
    return;
end

% ---------------------------------------------------------
% 2. Check ASCII magic: 'A2UD'
% ---------------------------------------------------------
if u(1) ~= uint8(65) || ...
   u(2) ~= uint8(50) || ...
   u(3) ~= uint8(85) || ...
   u(4) ~= uint8(68)

    decode_status = uint8(2);
    return;
end

% ---------------------------------------------------------
% 3. Check protocol version and record size
% ---------------------------------------------------------
version = read_u16_le(u, 5);
record_bytes = read_u16_le(u, 7);

if version ~= uint16(1)
    decode_status = uint8(3);
    return;
end

if record_bytes ~= uint16(RECORD_BYTES)
    decode_status = uint8(4);
    return;
end

% ---------------------------------------------------------
% 4. Read UDP header fields
% ---------------------------------------------------------
test_id = read_u32_le(u, 21);
packet_sequence = read_u32_le(u, 25);
first_sequence = read_u32_le(u, 29);
count = read_u16_le(u, 33);
expected_crc = read_u32_le(u, 37);

if count < uint16(1) || count > uint16(MAX_RECORDS)
    decode_status = uint8(5);
    return;
end

% ---------------------------------------------------------
% 5. Check payload length
% ---------------------------------------------------------
payload_bytes = RECORD_BYTES * double(count);
expected_bytes = HEADER_BYTES + payload_bytes;

if numel(u) < expected_bytes
    decode_status = uint8(6);
    return;
end

% ---------------------------------------------------------
% 6. Verify payload CRC-32
% ---------------------------------------------------------
computed_crc = crc32_ieee( ...
    u, HEADER_BYTES + 1, payload_bytes);

if computed_crc ~= expected_crc
    decode_status = uint8(7);
    return;
end

% ---------------------------------------------------------
% 7. Decode records
% ---------------------------------------------------------
for k = 1:double(count)

    base = HEADER_BYTES + 1 + ...
           (k - 1) * RECORD_BYTES;

    seq = read_u32_le(u, base);
    time_us = read_u32_le(u, base + 4);

    target = read_i32_le(u, base + 8);
    actual = read_i32_le(u, base + 12);

    records(k, 1) = double(seq);
    records(k, 2) = double(time_us) / 1.0e6;
    records(k, 3) = double(target);
    records(k, 4) = double(actual);

    records(k, 5) = double(read_u16_le(u, base + 16));
    records(k, 6) = double(read_u16_le(u, base + 18));
    records(k, 7) = double(read_u16_le(u, base + 20));
    records(k, 8) = double(read_u16_le(u, base + 22));

    records(k, 9) = double(read_u32_le(u, base + 24));
    records(k, 10) = double(read_u32_le(u, base + 28));

end

% ---------------------------------------------------------
% 8. Validate first sample sequence
% ---------------------------------------------------------
if uint32(records(1, 1)) ~= first_sequence
    decode_status = uint8(8);
    return;
end

% ---------------------------------------------------------
% 9. Maintain position origin per test ID
% ---------------------------------------------------------
persistent origin_test_id origin_puu origin_set

if isempty(origin_set)
    origin_set = false;
    origin_test_id = uint32(0);
    origin_puu = int32(0);
end

if ~origin_set || test_id ~= origin_test_id

    origin_test_id = test_id;
    origin_puu = int32(records(1, 4));
    origin_set = true;

end

% ---------------------------------------------------------
% 10. Fill fixed-size 20x6 output matrix
% ---------------------------------------------------------

% Fixed-size 20x5 output matrix
% Columns:
% 1 = Time (seconds)
% 2 = Target position (PUU)
% 3 = Actual position (PUU)
% 4 = Target angle (degrees)
% 5 = Actual angle (degrees)

for k = 1:double(count)

    samples(k,1) = records(k,2);
    samples(k,2) = records(k,3);
    samples(k,3) = records(k,4);

    samples(k,4) = ...
        (records(k,3) - double(origin_puu)) ...
        * (360.0 / PUU_PER_OUTPUT_REV);

    samples(k,5) = ...
        (records(k,4) - double(origin_puu)) ...
        * (360.0 / PUU_PER_OUTPUT_REV);

end

% ---------------------------------------------------------
% 11. Packet accepted
% ---------------------------------------------------------
valid = true;
decode_status = uint8(0);

end


% =========================================================
% Helper: unsigned 16-bit little-endian
% =========================================================
function y = read_u16_le(u, k)

y = bitor( ...
    uint16(u(k)), ...
    bitshift(uint16(u(k + 1)), 8));

end


% =========================================================
% Helper: unsigned 32-bit little-endian
% =========================================================
function y = read_u32_le(u, k)

y = bitor( ...
    uint32(u(k)), ...
    bitshift(uint32(u(k + 1)), 8));

y = bitor(y, bitshift(uint32(u(k + 2)), 16));
y = bitor(y, bitshift(uint32(u(k + 3)), 24));

end


% =========================================================
% Helper: signed 32-bit little-endian
% =========================================================
function y = read_i32_le(u, k)

raw = read_u32_le(u, k);

if raw >= uint32(2147483648)
    y = int32(int64(raw) - int64(4294967296));
else
    y = int32(raw);
end

end


% =========================================================
% Helper: IEEE CRC-32, reflected polynomial
% =========================================================
function crc = crc32_ieee(u, start_index, nbytes)

crc = uint32(4294967295);
poly = uint32(3988292384);

for n = 0:(nbytes - 1)

    crc = bitxor(crc, uint32(u(start_index + n)));

    for b = 1:8

        if bitand(crc, uint32(1)) ~= uint32(0)
            crc = bitxor(bitshift(crc, -1), poly);
        else
            crc = bitshift(crc, -1);
        end

    end

end

crc = bitxor(crc, uint32(4294967295));

end
