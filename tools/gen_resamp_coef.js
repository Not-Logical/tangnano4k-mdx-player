// Generates the polyphase prototype filter for the 62.5 kHz -> 46.875 kHz resampler.
// OPM sample period = 576 clk (36 MHz), output period = 768 clk.  gcd = 192 clk ->
// 3 exact phases per input sample.  Prototype length = 3 phases x 60 taps = 180,
// symmetric, so only the first 90 coefficients are stored (Q1.17, 18-bit signed).
//
// Output Nyquist is 23.4 kHz. Input content up to 31.25 kHz folds around it, so
// the stopband starts at 46.875 - 20 = 26.9 kHz to keep aliases out of 0..20 kHz.
//
// Memory image (1024 x 18): coefficients at 0..89, left history 896..959,
// right history 960..1023 (64 entries each), zero elsewhere.
// Usage: node tools/gen_resamp_coef.js > fpga/rtl/resamp_coef.hex
//        node tools/gen_resamp_coef.js --check
const L = 3, T = 60, N = L * T, HALF = N / 2;
const FSUP = 62500 * L;          // 187.5 kHz up-sampled rate
const FC = 23000;                // cutoff (pass <= 19 kHz, stop >= 26.9 kHz)
const BETA = 9.0;                // Kaiser beta (~90 dB)

function i0(x) { let s = 1, t = 1; for (let k = 1; k < 60; k++) { t *= (x / 2 / k) ** 2; s += t; } return s; }
const c = (N - 1) / 2;
const h = new Float64Array(N);
for (let i = 0; i < N; i++) {
  const t = i - c, r = t / c;
  const sinc = t === 0 ? 1 : Math.sin(2 * Math.PI * FC * t / FSUP) / (2 * Math.PI * FC * t / FSUP);
  h[i] = sinc * i0(BETA * Math.sqrt(Math.max(0, 1 - r * r))) / i0(BETA);
}
const sum = h.reduce((a, b) => a + b, 0);
for (let i = 0; i < N; i++) h[i] *= L / sum;
const q = Array.from(h.slice(0, HALF), v => Math.round(v * 131072));
if (Math.max(...q.map(Math.abs)) > 131071) throw new Error('coef overflow');

if (process.argv[2] === '--check') {
  const hq = new Float64Array(N);
  for (let i = 0; i < N; i++) hq[i] = q[i < HALF ? i : N - 1 - i] / 131072;
  let gmin = 9, gmax = 0;
  for (let p = 0; p < L; p++) { let g = 0; for (let k = 0; k < T; k++) g += hq[p + L * k]; gmin = Math.min(gmin, g); gmax = Math.max(gmax, g); }
  console.log(`phase DC gain ${gmin.toFixed(5)} .. ${gmax.toFixed(5)}`);
  const resp = f => { let re = 0, im = 0; for (let i = 0; i < N; i++) { re += hq[i] * Math.cos(2 * Math.PI * f * i / FSUP); im -= hq[i] * Math.sin(2 * Math.PI * f * i / FSUP); } return 20 * Math.log10(Math.hypot(re, im) / L); };
  for (const f of [1000, 10000, 15000, 18000, 19000, 20000, 22000, 23437, 25000, 26900, 28000, 31250]) console.log(`${f} Hz: ${resp(f).toFixed(2)} dB`);
  let worst = -999; for (let f = 26900; f <= FSUP / 2; f += 50) { const r = resp(f); if (r > worst) worst = r; }
  console.log(`worst stopband (>=26.9 kHz): ${worst.toFixed(1)} dB`);
} else {
  const out = [];
  for (let i = 0; i < 1024; i++) out.push(((i < HALF ? q[i] : 0) & 0x3ffff).toString(16).padStart(5, '0'));
  process.stdout.write(out.join('\n') + '\n');
}
