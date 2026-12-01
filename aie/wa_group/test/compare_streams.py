#!/usr/bin/env python3
"""compare_streams.py EXPECTED OUTPUT [--max-ulp N]

Compares the simulator's output stream against the model's expected stream, float by float.
Exit 0 only when every float is within --max-ulp ULP (default 0: bit-exact) and the lengths match.
Both files are text, whitespace-separated floats. Meow."""
import struct
import sys


def read_floats(path):
    values = []
    for line in open(path):
        if line.startswith("T "):
            continue  # aiesimulator timestamp line, "T <time> ps"
        for token in line.split():
            try:
                values.append(float(token))
            except ValueError:
                pass  # simulator banner lines such as "T 123 ns"
    return values


def ordered_bits(value):
    bits = struct.unpack("<i", struct.pack("<f", value))[0]
    return bits if bits >= 0 else -(bits & 0x7FFFFFFF)


def main():
    expected_path, output_path = sys.argv[1], sys.argv[2]
    max_ulp = int(sys.argv[sys.argv.index("--max-ulp") + 1]) if "--max-ulp" in sys.argv else 0
    expected, output = read_floats(expected_path), read_floats(output_path)
    if len(expected) != len(output):
        print(f"FAIL: {len(output)} floats out, {len(expected)} expected")
        return 1
    worst, bad, first_bad = 0, 0, None
    for index, (want, got) in enumerate(zip(expected, output)):
        ulp = abs(ordered_bits(want) - ordered_bits(got))
        worst = max(worst, ulp)
        if ulp > max_ulp:
            bad += 1
            first_bad = first_bad if first_bad is not None else (index, want, got)
    print(f"{len(expected)} floats, worst {worst} ULP, {bad} beyond {max_ulp} ULP")
    if bad:
        print(f"FAIL: first at float {first_bad[0]}: expected {first_bad[1]:.9e} got {first_bad[2]:.9e}")
        return 1
    print("PASS")
    return 0


sys.exit(main())
