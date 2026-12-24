#!/usr/bin/env node
/**
 * Paired comparison of two variants of one results file: per round, B minus A for every metric, with the 95%
 * confidence interval of the mean delta (Student t). A metric is listed when the interval excludes 0.
 *   node bench/pairs.js <results.jsonl> <A> <B> [--all]
 * Lower is better for every metric except `fps` and `samples`; those are flagged the other way round.
 */
const fs = require('fs');
const [file, A, B] = process.argv.slice(2);
const all = process.argv.includes('--all');
const T = [0, 12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228];
const rows = fs.readFileSync(file, 'utf8').trim().split('\n').map(l => JSON.parse(l)).filter(r => r.valid !== false && typeof r.value === 'number');
const by = new Map();
for (const r of rows) {
  if (r.variant !== A && r.variant !== B) continue;
  const key = `${r.suite}${r.screen ? ':' + r.screen : ''} ${r.metric}`;
  if (!by.has(key)) by.set(key, new Map());
  const rounds = by.get(key);
  if (!rounds.has(r.round)) rounds.set(r.round, {});
  rounds.get(r.round)[r.variant] = r.value;
}
const higherBetter = metric => /\.fps$|samples$/.test(metric);
const out = [];
for (const [key, rounds] of by) {
  const d = [...rounds.values()].filter(p => p[A] !== undefined && p[B] !== undefined).map(p => p[B] - p[A]);
  const n = d.length;
  if (n < 2) continue;
  const mean = d.reduce((a, b) => a + b, 0) / n;
  const sd = Math.sqrt(d.reduce((a, b) => a + (b - mean) ** 2, 0) / (n - 1));
  const half = (T[Math.min(n - 1, 10)] ?? 2.0) * sd / Math.sqrt(n);
  const base = [...rounds.values()].filter(p => p[A] !== undefined).map(p => p[A]).sort((a, b) => a - b);
  const median = base[Math.floor(base.length / 2)];
  const excludes = mean - half > 0 || mean + half < 0;
  const worse = higherBetter(key) ? mean < 0 : mean > 0;
  out.push({key, n, mean, lo: mean - half, hi: mean + half, pct: median ? (mean / median) * 100 : NaN, excludes, worse});
}
for (const r of out.filter(r => all || r.excludes).sort((a, b) => Number(b.excludes && b.worse) - Number(a.excludes && a.worse) || Math.abs(b.pct) - Math.abs(a.pct))) {
  console.log(`${r.excludes ? (r.worse ? 'WORSE ' : 'better') : 'noise '} ${r.key.padEnd(58)} n=${r.n} delta ${r.mean.toFixed(1)} [${r.lo.toFixed(1)}, ${r.hi.toFixed(1)}] ${Number.isFinite(r.pct) ? r.pct.toFixed(1) + '%' : ''}`);
}
