"""ATRAC9 setup bytes used by FMOD 1.10's FSB5 reader (Vita).

The four configuration bytes are copied from RIFF fmt[44:48]. FMOD 1.10 expects
chunk 9 to PREFIX them with a little-endian superframe byte count. A bare config
is an older FSB layout and produces ERR_INTERNAL in the Vita 1.10.19 module.
"""
import struct


def superframe_bytes(config):
    if len(config) != 4 or config[0] != 0xfe:
        raise ValueError('ATRAC9 config must be four bytes starting with FE')
    value = int.from_bytes(config, 'big')
    frame_bytes = ((value >> 5) & 0x7ff) + 1
    # ATRAC9 frame size multiplier is bits 3..4, encoded as an exponent.
    exponent = (value >> 3) & 3
    return frame_bytes << exponent


def fsb_setup(config):
    return struct.pack('<I', superframe_bytes(config)) + config


def validate_fsb_setup(setup):
    if len(setup) != 8:
        raise ValueError('FMOD 1.10 ATRAC9 setup must be 8 bytes (size + config)')
    expected = superframe_bytes(setup[4:])
    if struct.unpack_from('<I', setup)[0] != expected:
        raise ValueError('ATRAC9 setup superframe size does not match config')
    return setup[4:]
