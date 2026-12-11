#!/usr/bin/env python3
"""Measure PCM16 captures without hiding startup shifts or unmatched tails."""

import argparse
import array
import json
import math
from pathlib import Path
import sys
import wave


def load_capture(path):
    with wave.open(str(path), 'rb') as source:
        if source.getsampwidth() != 2 or source.getcomptype() != 'NONE':
            raise ValueError('Expected uncompressed PCM16: ' + str(path))
        channels = source.getnchannels()
        rate = source.getframerate()
        frames = source.getnframes()
        pcm = array.array('h', source.readframes(frames))
    if sys.byteorder != 'little':
        pcm.byteswap()
    if not channels or not rate or not frames or len(pcm) != frames * channels:
        raise ValueError('Empty or incomplete capture: ' + str(path))
    onset = next((i // channels for i, value in enumerate(pcm) if value), None)
    if onset is None:
        raise ValueError('Silent capture: ' + str(path))
    return pcm, channels, rate, frames, onset


def difference(reference, candidate, channels, reference_start, candidate_start):
    reference_offset = reference_start * channels
    candidate_offset = candidate_start * channels
    count = min(len(reference) - reference_offset, len(candidate) - candidate_offset)
    if count <= 0:
        raise ValueError('Captures do not overlap')
    maximum = total_squared = above_one = 0
    for a, b in zip(reference[reference_offset:reference_offset + count],
                    candidate[candidate_offset:candidate_offset + count]):
        error = abs(a - b)
        maximum = max(maximum, error)
        total_squared += error * error
        above_one += error > 1
    return {
        'frames': count // channels,
        'maximum_pcm_difference': maximum,
        'rms_pcm_difference': math.sqrt(total_squared / count),
        'samples_above_one_step': above_one,
        'reference_tail_frames': (len(reference) - reference_offset - count) // channels,
        'candidate_tail_frames': (len(candidate) - candidate_offset - count) // channels,
        'reference_tail_peak': max(map(abs, reference[reference_offset + count:]), default=0),
        'candidate_tail_peak': max(map(abs, candidate[candidate_offset + count:]), default=0),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('reference', type=Path)
    parser.add_argument('candidate', type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    reference, channels, rate, reference_frames, reference_onset = load_capture(args.reference)
    candidate, candidate_channels, candidate_rate, candidate_frames, candidate_onset = load_capture(args.candidate)
    if (channels, rate) != (candidate_channels, candidate_rate):
        raise ValueError('Capture rates or channel counts differ')

    # Onset alignment diagnoses sample content. It must not count as equal
    # startup latency, and any unpaired end of a capture stays visible below.
    shift = candidate_onset - reference_onset
    result = {
        'reference': str(args.reference),
        'candidate': str(args.candidate),
        'rate': rate,
        'channels': channels,
        'reference_frames': reference_frames,
        'candidate_frames': candidate_frames,
        'reference_onset': reference_onset,
        'candidate_onset': candidate_onset,
        'onset_shift_frames': shift,
        'onset_shift_ms': shift * 1000 / rate,
        'same_onset_and_duration': shift == 0 and reference_frames == candidate_frames,
        'unaligned': difference(reference, candidate, channels, 0, 0),
        'onset_aligned': difference(reference, candidate, channels,
                                    max(-shift, 0), max(shift, 0)),
    }
    output = json.dumps(result, indent=4) + '\n'
    if args.output:
        args.output.write_text(output)
    print(output, end='')


if __name__ == '__main__':
    main()
