#!/usr/bin/env python3
"""Render a short four-channel chiptune score to a Tab5-ready WAV."""

from __future__ import annotations

import argparse
from array import array
import json
import math
from pathlib import Path
import sys
import wave


CPU_HZ = 1_789_773
RATE = 48_000
OVERSAMPLE = 4
CHIP_RATE = RATE * OVERSAMPLE
MAX_FRAMES = RATE * 22
DUTY = (
    (0, 1, 0, 0, 0, 0, 0, 0),
    (0, 1, 1, 0, 0, 0, 0, 0),
    (0, 1, 1, 1, 1, 0, 0, 0),
    (1, 0, 0, 1, 1, 1, 1, 1),
)
TRIANGLE = tuple(range(15, -1, -1)) + tuple(range(16))
NOISE_PERIOD = (4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068)
CHANNELS = ("pulse1", "pulse2", "triangle", "noise")


def number(data, key, minimum, maximum):
    value = data.get(key)
    if type(value) not in (int, float) or not minimum <= value <= maximum:
        raise ValueError(f"{key} must be a number from {minimum} to {maximum}")
    return value


def integer(data, key, minimum, maximum, default=None):
    value = data.get(key, default)
    if type(value) is not int or not minimum <= value <= maximum:
        raise ValueError(f"{key} must be an integer from {minimum} to {maximum}")
    return value


def level_at(tick, volume, decay):
    return max(0, volume - tick * 60 // (CHIP_RATE * decay)) if decay else volume


def pitched(channel, count, event):
    midi = integer(event, "note", 24, 108)
    frequency = 440 * 2 ** ((midi - 69) / 12)
    if channel == "triangle":
        divider = round(CPU_HZ / (32 * frequency))
        return bytes(TRIANGLE[(tick * CPU_HZ // (CHIP_RATE * divider)) % 32]
                     for tick in range(count))
    divider = 2 * round(CPU_HZ / (16 * frequency))
    pattern = DUTY[integer(event, "duty", 0, 3, 1)]
    volume = integer(event, "volume", 0, 15, 12)
    decay = integer(event, "decay", 0, 60, 0)
    return bytes(pattern[(tick * CPU_HZ // (CHIP_RATE * divider)) % 8]
                 * level_at(tick, volume, decay) for tick in range(count))


def noise(count, event, register):
    period = NOISE_PERIOD[integer(event, "period", 0, 15)]
    volume = integer(event, "volume", 0, 15, 10)
    decay = integer(event, "decay", 0, 60, 1)
    mode = event.get("short", False)
    if not isinstance(mode, bool):
        raise ValueError("short must be true or false")
    tap = 6 if mode else 1
    divisor = CHIP_RATE * period
    bits = bytearray(count)
    clock = 0
    for tick in range(count):
        until = tick * CPU_HZ // divisor
        while clock < until:
            feedback = (register ^ (register >> tap)) & 1
            register = (register >> 1) | (feedback << 14)
            clock += 1
        if not register & 1:
            bits[tick] = level_at(tick, volume, decay)
    return bits, register


def render_channels(score):
    bpm = number(score, "bpm", 30, 300)
    beats = number(score, "beats", 0.1, 110)
    frames = round(beats * 60 * RATE / bpm)
    if not 1 <= frames <= MAX_FRAMES:
        raise ValueError("score must fit in 22 seconds for USB transfer")

    channels = []
    for channel in CHANNELS:
        events = score.get(channel, [])
        if not isinstance(events, list) or any(not isinstance(event, dict) for event in events):
            raise ValueError(f"{channel} must be an array of objects")
        track = bytearray(frames * OVERSAMPLE)
        samples_per_beat = 60 * CHIP_RATE / bpm
        head = 0
        register = 1
        events = sorted(events, key=lambda event: number(event, "at", 0, beats))
        for index, event in enumerate(events, 1):
            start_beat = number(event, "at", 0, beats)
            length = number(event, "length", 0.001, beats)
            start = round(start_beat * samples_per_beat)
            stop = min(len(track), round((start_beat + length) * samples_per_beat))
            if start < head or start >= stop or start_beat + length > beats + 1e-9:
                raise ValueError(f"{channel} event {index} overlaps or exceeds score length")
            if channel == "noise":
                block, register = noise(stop - start, event, register)
            else:
                block = pitched(channel, stop - start, event)
            track[start:stop] = block
            head = stop
        channels.append(track)
    return channels


def mix_channels(channels):
    # Approximate the separate pulse and triangle/noise DAC groups.
    pulse_mix = [95.88 * i / (8128 + 100 * i) for i in range(31)]
    tnd_mix = []
    for triangle in range(16):
        row = []
        for noise_level in range(16):
            drive = triangle / 8227 + noise_level / 12241
            row.append(159.79 * drive / (1 + 100 * drive))
        tnd_mix.append(row)

    # Average four samples before low-pass filtering and removing DAC DC bias.
    per_tick = iter(zip(*channels))
    high_a = math.exp(-2 * math.pi * 90 / RATE)
    low_a = math.exp(-2 * math.pi * 14_000 / RATE)
    previous_input = hp = lp = 0.0
    output = array("f")
    for _ in range(len(channels[0]) // OVERSAMPLE):
        sample = 0.0
        for _ in range(OVERSAMPLE):
            p1, p2, triangle, noise_level = next(per_tick)
            sample += pulse_mix[p1 + p2] + tnd_mix[triangle][noise_level]
        sample /= OVERSAMPLE
        hp = high_a * (hp + sample - previous_input)
        lp = low_a * lp + (1 - low_a) * hp
        output.append(lp)
        previous_input = sample
    return output


def write_wav(path, samples):
    peak = max(map(abs, samples))
    if not peak:
        raise ValueError("score is silent; add an audible note or noise hit")
    scaled = array("h", (round(value * (24_000 / peak)) for value in samples))
    if sys.byteorder != "little":
        scaled.byteswap()
    with path.open("xb") as file:
        with wave.open(file, "wb") as output:
            output.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
            output.writeframes(scaled.tobytes())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("score", type=Path, help="JSON score with beat offsets and MIDI pitches")
    parser.add_argument("output", type=Path, help="new 48 kHz mono 16-bit PCM WAV")
    args = parser.parse_args()
    try:
        score = json.loads(args.score.read_text(encoding="utf-8"))
        if not isinstance(score, dict):
            raise ValueError("score must be a JSON object")
        if args.output.suffix.lower() != ".wav":
            raise ValueError("output must have a .wav extension")
        result = mix_channels(render_channels(score))
        write_wav(args.output, result)
        print(f"{args.output} ({len(result) / RATE:.3f} s)")
    except (ValueError, OSError, wave.Error) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")


if __name__ == "__main__":
    main()
