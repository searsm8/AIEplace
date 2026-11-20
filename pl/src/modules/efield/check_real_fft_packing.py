#!/usr/bin/env python3
"""Checks (double precision, numpy) that every field-solve transform can share one complex FFT between two real rows.

The FFT is complex, but each row the field solve transforms is real: the DCT's input is real, and the IDCT's and
IDXST's outputs are real. A complex FFT of two real rows packed as z = a + i*b separates exactly afterwards, so two
rows cost one FFT. Checked here against the golden's definitions (sw_only DCT.cpp):
  forward  DCT-II  X_k = sum x_n cos(pi/N (n+1/2) k): Makhoul shuffle, pack, FFT, split Z[k] / conj Z[N-k], twiddle
  inverse  DCT-III y_k = x_0/2 + sum_{n>=1} x_n cos(pi/N (k+1/2) n): Hermitian V_k = e^{+i pi k/2N} (X_k - i X_{N-k}),
           whose inverse FFT is REAL, so V_a + i V_b gives row a in the real part, row b in the imaginary part
  IDXST    the same with the input reversal and odd-output sign flip
  one row as a half-length (N/2) complex FFT, forward (the other form of the same saving)
The inverse FFT is built from the forward one, ifft(V) = conj(fft(conj V)) / N: the AIE only ever runs a forward FFT.
Note the IDCT form efield_CU uses today (Re of the FFT of a complex input) cannot pack: it throws half the FFT away.
Exit 0 iff every check is under 1e-11. Usage: python3 check_real_fft_packing.py   Meow."""
import sys
import numpy as np

N = 1024
BOUND = 1e-11
rng = np.random.default_rng(1)
n = np.arange(N)
k = np.arange(N)
cos_table = np.cos(np.pi / N * np.outer(n + 0.5, k))      # [n, k]
shuffle = np.where(n < N // 2, 2 * n, 2 * N - 1 - 2 * n)    # Makhoul: v[n] = x[shuffle[n]]
twiddle = np.exp(-1j * np.pi * k / (2 * N))


def dct2(x):
    return cos_table.T @ x


def dct3(x):
    return 0.5 * x[0] + cos_table[:, 1:] @ x[1:]


def reverse(x):
    return np.concatenate(([x[0]], x[:0:-1]))               # x'(0) = x(0), x'(n) = x(N - n), as the golden


def idxst(x):
    y = dct3(reverse(x))
    y[1::2] *= -1
    return y


def ifft_from_fft(spectrum):
    return np.conj(np.fft.fft(np.conj(spectrum))) / N


def hermitian(x):
    x_mirror = np.zeros(N)
    x_mirror[1:] = x[:0:-1]
    return np.conj(twiddle) * (x - 1j * x_mirror)


def unshuffle(v):
    y = np.empty(N)
    y[shuffle] = v
    return y


def rel_err(got, want):
    return np.abs(got - want).max() / np.abs(want).max()


row_a, row_b = rng.standard_normal(N), rng.standard_normal(N)
errors = {}

spectrum = np.fft.fft(row_a[shuffle] + 1j * row_b[shuffle])
mirror = np.conj(spectrum[(-k) % N])
spec_a, spec_b = (spectrum + mirror) / 2, (spectrum - mirror) / 2j
errors['DCT, two rows per FFT'] = max(rel_err((twiddle * spec_a).real, dct2(row_a)),
                                      rel_err((twiddle * spec_b).real, dct2(row_b)))

packed = ifft_from_fft(hermitian(row_a) + 1j * hermitian(row_b))
errors['IDCT, two rows per FFT'] = max(rel_err(unshuffle(packed.real) * N / 2, dct3(row_a)),
                                       rel_err(unshuffle(packed.imag) * N / 2, dct3(row_b)))

packed = ifft_from_fft(hermitian(reverse(row_a)) + 1j * hermitian(reverse(row_b)))
out_a, out_b = unshuffle(packed.real) * N / 2, unshuffle(packed.imag) * N / 2
out_a[1::2] *= -1
out_b[1::2] *= -1
errors['IDXST, two rows per FFT'] = max(rel_err(out_a, idxst(row_a)), rel_err(out_b, idxst(row_b)))

half = np.arange(N // 2)
shuffled = row_a[shuffle]
spectrum = np.fft.fft(shuffled[0::2] + 1j * shuffled[1::2])
mirror = np.conj(spectrum[(-half) % (N // 2)])
even, odd = (spectrum + mirror) / 2, (spectrum - mirror) / 2j
odd = np.exp(-2j * np.pi * half / N) * odd
full = np.concatenate((even + odd, even - odd))
errors['DCT, one row as an N/2 FFT'] = rel_err((twiddle * full).real, dct2(row_a))

failed = False
for name, err in errors.items():
    ok = err < BOUND
    failed |= not ok
    print(f'{"ok  " if ok else "FAIL"} {name:28s} rel err {err:.2e} (bound {BOUND:g})')
sys.exit(1 if failed else 0)
