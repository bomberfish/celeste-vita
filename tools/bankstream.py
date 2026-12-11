"""Keep large FADPCM music waves out of the resident sample pool."""

import struct


RESIDENT_LIMIT = 2 * 1024 * 1024


def stream_large_music(data, samples):
    if data[:4] != b"RIFF" or data[8:12] != b"FEV ":
        raise ValueError("Expected an FEV bank")
    if struct.unpack_from("<I", data, 4)[0] + 8 != len(data):
        raise ValueError("Truncated FEV bank")
    changes = []

    def walk(start, end, depth=0):
        if depth >= 16:
            raise ValueError("Bank nesting is too deep")
        offset = start
        while offset + 8 <= end:
            tag, length = struct.unpack_from("<4sI", data, offset)
            body = offset + 8
            if body + length > end:
                raise ValueError("Truncated bank chunk")
            if tag == b"LIST":
                if length < 4:
                    raise ValueError("Invalid LIST chunk")
                walk(body + 4, body + length, depth + 1)
            elif tag == b"WAV ":
                if length != 30:
                    raise ValueError("Unsupported wave metadata")
                version, bank_index, index, mode = struct.unpack_from("<IHII", data, body + 16)
                if version != 12 or bank_index != 0 or index >= len(samples) or mode not in (0, 2):
                    raise ValueError("Unsupported wave layout or loading mode")
                sample = samples[index]
                encoded_size = ((sample.frames + 255) // 256) * 140 * sample.channels
                # WAV+26 is the load type: 2 is streaming. Confirmed against
                # Studio IsStream and actual channel modes in FMOD 1.10.
                if mode == 0 and encoded_size > RESIDENT_LIMIT:
                    changes.append(body + 26)
            offset = body + length + (length & 1)

    walk(12, len(data))
    output = bytearray(data)
    for offset in changes:
        struct.pack_into("<I", output, offset, 2)
    return bytes(output), changes
