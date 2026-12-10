# examples/libs/vfft_bench.vy — vfft workload for bench.ps1.
#
# The whole job of this program is to run the FFT a large number of
# times and print a deterministic checksum. bench.ps1 wraps it and
# reports wall time and peak RSS. No internal timing.

use external "vfft/vfft.vy";
use native vmath;

ruleset { dynamic_casting };

N     :: Int64 := 1024;
ITERS :: Int64 := 100000;

# Seed a fixed signal so the checksum is reproducible across runs.
vmath.seed(42);

re :: Array<Float64> := [];
im :: Array<Float64> := [];
through i :: 0..N-1 -> loop {
    re.push(vmath.random_float(-0.99, 0.99));
    im.push(0.0);
};

# Forward + inverse per iteration keeps magnitudes bounded — 100,000
# forward-only passes would overflow re[0] to +inf and NaN. Round-tripping
# via forward_typed/inverse_typed also exercises the zero-copy inverse
# path so the benchmark measures both transforms.
vfft.forward_typed(re, im);
vfft.inverse_typed(re, im);

through it :: 0..ITERS-1 -> loop {
    region step {
        vfft.forward_typed(re, im);
        vfft.inverse_typed(re, im);
    };
};

# A fixed bin index, printed at full precision. bench.ps1 compares
# this across runs to prove the loop actually executed.
out("checksum: " + string(re[0]));
