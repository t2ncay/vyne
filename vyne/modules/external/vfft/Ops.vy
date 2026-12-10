# vfft/Ops.vy — user-facing transforms with cached plan per N.

ruleset { dynamic_casting };

use "Kernels.vy";
use native vmath;

module vfft;

interface Plan {
    n          :: Int64,
    bits       :: Int64,
    tw_re      :: Array<Float64>,
    tw_im      :: Array<Float64>,
    bitrev     :: Array<Int64>,
    scratch_re :: Array<Float64>,
    scratch_im :: Array<Float64>,
}

fn :: vfft make_plan(n :: Int64) -> vfft.Plan {
    bits :: Int64 := vfft.log2_exact(n);
    half :: Int64 := n / 2;
    two_pi :: Float64 := 6.283185307179586;

    tw_re :: Array<Float64> := [];
    tw_im :: Array<Float64> := [];
    through k :: 0..half-1 -> loop {
        theta :: Float64 := 0.0 - two_pi * float64(k) / float64(n);
        tw_re.push(vmath.cos(theta));
        tw_im.push(vmath.sin(theta));
    };

    bitrev :: Array<Int64> := [];
    scratch_re :: Array<Float64> := [];
    scratch_im :: Array<Float64> := [];
    through i :: 0..n-1 -> loop {
        bitrev.push(vfft.bit_reverse(i, bits));
        scratch_re.push(0.0);
        scratch_im.push(0.0);
    };

    return vfft.Plan(n, bits, tw_re, tw_im, bitrev, scratch_re, scratch_im);
}

# Cached plan. Invalid when _plan_n doesn't match the requested N.
_plan   :: vfft.Plan := null;
_plan_n :: Int64     := 0;

fn :: vfft ensure_plan(n :: Int64) -> Int64 {
    if _plan_n == n { return 0; }
    _plan   = vfft.make_plan(n);
    _plan_n = n;
    return 0;
}

# --- General API (accepts untyped Array, uses persistent scratch) ---

fn :: vfft forward(re :: Array, im :: Array) -> Int64 {
    n :: Int64 := re.size();
    if n <= 1 { return 0; }
    vfft.ensure_plan(n);

    through i :: 0..n-1 -> loop {
        _plan.scratch_re[i] = re[i];
        _plan.scratch_im[i] = im[i];
    };

    vfft.fft_kernel(_plan.scratch_re, _plan.scratch_im, _plan.n, _plan.bits,
                    _plan.tw_re, _plan.tw_im, _plan.bitrev);

    through i :: 0..n-1 -> loop {
        re[i] = _plan.scratch_re[i];
        im[i] = _plan.scratch_im[i];
    };
    return 0;
}

fn :: vfft inverse(re :: Array, im :: Array) -> Int64 {
    n :: Int64 := re.size();
    if n <= 1 { return 0; }
    vfft.ensure_plan(n);

    through i :: 0..n-1 -> loop {
        _plan.scratch_re[i] = re[i];
        _plan.scratch_im[i] = 0.0 - im[i];
    };

    vfft.fft_kernel(_plan.scratch_re, _plan.scratch_im, _plan.n, _plan.bits,
                    _plan.tw_re, _plan.tw_im, _plan.bitrev);

    inv_n :: Float64 := 1.0 / float64(n);
    through i :: 0..n-1 -> loop {
        re[i] = _plan.scratch_re[i] * inv_n;
        im[i] = (0.0 - _plan.scratch_im[i]) * inv_n;
    };
    return 0;
}

# --- Zero-Copy Typed API (caller must pass Array<Float64>) ---

fn :: vfft forward_typed(re :: Array<Float64>, im :: Array<Float64>) -> Int64 {
    n :: Int64 := re.size();
    if n <= 1 { return 0; }
    vfft.ensure_plan(n);

    vfft.fft_kernel(re, im, _plan.n, _plan.bits,
                    _plan.tw_re, _plan.tw_im, _plan.bitrev);
    return 0;
}

fn :: vfft inverse_typed(re :: Array<Float64>, im :: Array<Float64>) -> Int64 {
    n :: Int64 := re.size();
    if n <= 1 { return 0; }
    vfft.ensure_plan(n);

    through i :: 0..n-1 -> loop {
        im[i] = 0.0 - im[i];
    };

    vfft.fft_kernel(re, im, _plan.n, _plan.bits,
                    _plan.tw_re, _plan.tw_im, _plan.bitrev);

    inv_n :: Float64 := 1.0 / float64(n);
    through i :: 0..n-1 -> loop {
        re[i] = re[i] * inv_n;
        im[i] = (0.0 - im[i]) * inv_n;
    };
    return 0;
}

fn :: vfft next_pow2(n :: Int64) -> Int64 {
    if n <= 1 { return 1; }
    r :: Int64 := 1;
    while r < n { r = r * 2; }
    return r;
}
