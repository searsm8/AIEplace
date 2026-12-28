#!/usr/bin/env python3
"""compare_packets.py EXPECTED OUTPUT -- the simulator's answer packets against the model's, bit for bit.

Both files are PLIO text: 4 int32 words a line, "TLAST" before a packet's last line, "T <time>" stamps
(aiesimulator) ignored. Answers arrive interleaved across tiles (pktmerge), so packets are matched by
their tag (word 2). Word 0 (the tile.s packet header) is not compared: x86sim writes the bare id, the
cycle-accurate simulator the full header. Every other word must be equal. Exit 0 only if every expected packet arrived exactly once and matched.
Also prints the number of answer packets per tile header. Meow."""
import sys
from collections import Counter


def packets(path):
    out, current = [], []
    last_next = False
    for line in open(path):
        tokens = line.split()
        if not tokens or tokens[0] == "T":
            continue
        if tokens[0] == "TLAST":
            last_next = True
            continue
        current += [int(t) & 0xFFFFFFFF for t in tokens]
        if last_next:
            out.append(current)
            current, last_next = [], False
    if current:
        out.append(current)  # an unterminated tail is reported as its own (bad) packet
    return out


def main():
    expected, output = packets(sys.argv[1]), packets(sys.argv[2])
    by_tag = {}
    for packet in output:
        by_tag.setdefault(packet[2] if len(packet) > 2 else -1, []).append(packet)
    bad, words, tiles = 0, 0, Counter()
    for want in expected:
        got_list = by_tag.pop(want[2], [])
        if len(got_list) != 1:
            print(f"FAIL: tag {want[2]}: {len(got_list)} answers")
            bad += 1
            continue
        got = got_list[0]
        tiles[got[0] & 0x1F] += 1
        if len(got) != len(want) or got[1:] != want[1:]:
            first = next((i for i in range(1, min(len(got), len(want))) if got[i] != want[i]), None)
            print(f"FAIL: tag {want[2]}: {len(got)} words vs {len(want)}, first difference at word {first}")
            bad += 1
        words += len(want)
    if by_tag:
        print(f"FAIL: {sum(len(v) for v in by_tag.values())} answers with unexpected tags {sorted(by_tag)[:5]}")
        bad += 1
    print(f"{len(expected)} packets, {words} words, answers per tile id {dict(sorted(tiles.items()))}")
    print("FAIL" if bad else "PASS: bit-exact")
    return 1 if bad else 0


sys.exit(main())
