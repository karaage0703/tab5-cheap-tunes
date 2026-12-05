#!/usr/bin/env python3
# /// script
# requires-python = ">=3.10"
# dependencies = ["pyserial==3.5"]
# ///
"""Play host audio on Tab5 or save its microphone capture over USB Serial/JTAG."""
import argparse
from pathlib import Path
import sys
import time
import wave
import zlib

RATE = 48_000
CHANNELS = 2
SAMPLE_BYTES = 2
MAX_INPUT_SECONDS = 22
LOAD_CHUNK_BYTES = 4096
READ_CHUNK_BYTES = 16384
TRANSFER_TIMEOUT = 60
IDLE_TIMEOUT = 5


def read_wav(source):
    with wave.open(str(source), "rb") as wav:
        if (wav.getframerate(), wav.getnchannels(), wav.getsampwidth(), wav.getcomptype()) != (
            RATE, 1, SAMPLE_BYTES, "NONE"
        ):
            raise ValueError("Expected uncompressed 48 kHz, 16-bit mono WAV")
        frames = wav.getnframes()
        if not 0 < frames <= RATE * MAX_INPUT_SECONDS:
            raise ValueError(f"Expected a WAV of up to {MAX_INPUT_SECONDS} seconds")
        pcm = wav.readframes(frames)
        if len(pcm) != frames * SAMPLE_BYTES:
            raise ValueError("Truncated source WAV")
    return pcm


def read_source(source, raw):
    if not raw:
        return read_wav(source)
    limit = RATE * SAMPLE_BYTES * MAX_INPUT_SECONDS
    with source.open("rb") as stream:
        pcm = stream.read(limit + 1)
    if not 0 < len(pcm) <= limit or len(pcm) % SAMPLE_BYTES:
        raise ValueError("Expected up to 22 seconds of 48 kHz mono s16le PCM")
    return pcm


class SerialReader:
    def __init__(self, port):
        self.port = port
        self.buffer = bytearray()

    def fill(self):
        # Timeout is short (0.1 s). Read at least one byte, or drain queued data.
        count = min(READ_CHUNK_BYTES, max(1, self.port.in_waiting))
        self.buffer.extend(self.port.read(count))

    def line(self, deadline):
        while time.monotonic() < deadline:
            end = self.buffer.find(b"\n")
            if end >= 512 or (end < 0 and len(self.buffer) >= 512):
                raise ValueError("Tab5 response line too long")
            if end >= 0:
                line = bytes(self.buffer[:end]).strip()
                del self.buffer[:end + 1]
                if line.startswith(b"TAB5 ERR "):
                    raise ValueError(line.decode("ascii", errors="replace"))
                return line
            self.fill()
        raise ValueError("Timed out waiting for Tab5 response")

    def expect(self, expected, deadline):
        while self.line(deadline) != expected:
            pass

    def pcm(self, size):
        pcm = bytearray()
        deadline = time.monotonic() + TRANSFER_TIMEOUT
        idle = time.monotonic() + IDLE_TIMEOUT
        while len(pcm) < size:
            if self.buffer:
                count = min(size - len(pcm), len(self.buffer))
                pcm.extend(self.buffer[:count])
                del self.buffer[:count]
                idle = time.monotonic() + IDLE_TIMEOUT
            elif time.monotonic() < min(deadline, idle):
                self.fill()
            else:
                raise ValueError(f"Incomplete PCM ({len(pcm)}/{size} bytes)")
        return pcm


def read_response(reader, record):
    deadline = time.monotonic() + TRANSFER_TIMEOUT
    while True:
        line = reader.line(deadline)
        if line == b"TAB5 DONE" and not record:
            return None
        if line.startswith(b"TAB5PCM ") and record:
            protocol, version, rate, channels, length, crc = line.split()
            byte_count = int(length)
            frame_bytes = CHANNELS * SAMPLE_BYTES
            if ((protocol, version, int(rate), int(channels)) != (b"TAB5PCM", b"1", RATE, CHANNELS)
                or not 0 < byte_count <= RATE * frame_bytes * (MAX_INPUT_SECONDS + 1)
                or byte_count % frame_bytes):
                raise ValueError(f"Unsupported capture header {line!r}")
            pcm = reader.pcm(byte_count)
            if zlib.crc32(pcm) != int(crc, 16):
                raise ValueError("PCM CRC mismatch")
            deadline = time.monotonic() + IDLE_TIMEOUT
            if reader.line(deadline) or reader.line(deadline) != b"TAB5 DONE":
                raise ValueError("Missing capture trailer")
            return pcm


def send(port, chunk):
    if port.write(chunk) != len(chunk):
        raise ValueError("Incomplete serial write")


def upload_pcm(reader, pcm):
    port = reader.port
    deadline = time.monotonic() + TRANSFER_TIMEOUT
    send(port, f"\nLOAD {len(pcm)} {zlib.crc32(pcm):08x}\n".encode("ascii"))
    reader.expect(f"TAB5 READY {LOAD_CHUNK_BYTES}".encode("ascii"),
                  min(deadline, time.monotonic() + IDLE_TIMEOUT))
    for offset in range(0, len(pcm), LOAD_CHUNK_BYTES):
        chunk = pcm[offset:offset + LOAD_CHUNK_BYTES]
        send(port, chunk)
        expected = b"TAB5 ACK" if offset + len(chunk) == len(pcm) else b"TAB5 NEXT"
        reader.expect(expected, min(deadline, time.monotonic() + IDLE_TIMEOUT))


def serial_command(port_name, output, source_pcm):
    import serial

    port = serial.Serial(baudrate=115200, timeout=0.1, write_timeout=3, exclusive=True)
    port.dtr = False
    port.rts = False
    port.port = port_name
    with port:
        port.reset_input_buffer()
        reader = SerialReader(port)
        upload_pcm(reader, source_pcm)
        send(port, b"\nREC\n" if output is not None else b"\nPLAY\n")
        pcm = read_response(reader, record=output is not None)
    if output is not None:
        with output.open("xb") as stream, wave.open(stream, "wb") as wav:
            wav.setparams((CHANNELS, SAMPLE_BYTES, RATE, 0, "NONE", "not compressed"))
            wav.writeframes(pcm)
        print(f"{output} ({len(pcm) / (RATE * CHANNELS * SAMPLE_BYTES):.3f} s)")
    else:
        print("Tab5 playback complete")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    record = commands.add_parser("record", help="Play once and save the stereo microphone capture as WAV")
    play = commands.add_parser("play", help="Play once without recording")
    for command in (record, play):
        command.add_argument("port", help="USB Serial/JTAG serial port")
        command.add_argument("--source", type=Path, required=True, help="48 kHz, 16-bit mono WAV")
        command.add_argument("--raw", action="store_true", help="Read --source as raw 48 kHz mono s16le PCM")
    record.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        output = getattr(args, "output", None)
        if output is not None and output.exists():
            raise FileExistsError(f"Output already exists: {output}")
        pcm = read_source(args.source, args.raw)
        serial_command(args.port, output, pcm)
    except (ImportError, OSError, ValueError, EOFError, wave.Error) as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
