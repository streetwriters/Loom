'use strict';
// Turns the lines the native probe and the app write (see BenchProbe.kt / BenchProbe.mm and
// src/bench/probe.ts) into metrics. The vocabulary is the same on both platforms; every time is
// milliseconds since the process was created.

const median = values => {
  const v = values.filter(Number.isFinite).sort((a, b) => a - b);
  if (!v.length) return NaN;
  const mid = (v.length - 1) / 2;
  return (v[Math.floor(mid)] + v[Math.ceil(mid)]) / 2;
};

// `key=value` pairs of a probe line.
function kv(line) {
  const out = {};
  for (const m of line.matchAll(/(\w+)=("[^"]*"|\S+)/g)) out[m[1]] = m[2].replace(/^"|"$/g, '');
  return out;
}

// Step labels look like `4:fling#2/3:nav-chats`; the metric name is the innermost step name.
const stepName = label => label.split('/').pop().replace(/^\d+:/, '');

function parseLines(lines) {
  const events = []; // {kind, id, t, ...}
  const results = [];
  const needs = [];
  const progress = [];
  let done = false;
  let error = null;
  for (const raw of lines) {
    const line = raw.replace(/^(LoomBench )?(js )?/, '').trim();
    let m;
    if ((m = line.match(/^\[bench\] result (\{.*\})/))) {
      try { results.push(JSON.parse(m[1])); } catch {}
    } else if ((m = line.match(/^\[bench\] need (\{.*\})/))) {
      try { needs.push(JSON.parse(m[1])); } catch {}
    } else if ((m = line.match(/^\[bench\] progress (\{.*\})/))) {
      try { progress.push(JSON.parse(m[1])); } catch {}
    } else if (/^\[(bench|glyphs)\] done/.test(line) || line.startsWith('listscroll end')) done = true;
    else if (line.startsWith('listscroll none')) error = 'no scroll view';
    else if ((m = line.match(/^\[bench\] error (.*)/))) error = m[1];
    else if ((m = line.match(/^(mark|arm|content_in_window|content_drawn|frame_committed|list_attached|list_first_row|list_filled|down|frames|cpu|blank|mem|window_start|launched)\b(.*)/))) {
      const f = kv(m[2]);
      let kind = m[1];
      if (kind === 'mark') kind = f.name = m[2].trim().split(' ')[0];
      events.push({kind, ...f, t: Number(f.t)});
    }
  }
  return {events, results, needs, progress, done, error};
}

function buildMetrics(parsed, extra = {}) {
  const out = new Map(); // metric -> samples[]
  const add = (name, v) => {
    if (!Number.isFinite(v)) return;
    if (!out.has(name)) out.set(name, []);
    out.get(name).push(v);
  };
  const downs = [];
  const frameCounts = {};
  const navStarts = {};
  const startMarks = {};
  let hostMounted = -1;
  let lastResponse = -1; // the data server's replies carry real network jitter; the render after the last one does not
  for (const e of parsed.events) {
    if (e.kind === 'response') lastResponse = e.t;
    else if (e.kind === 'down') downs.push(e.t);
    else if (e.kind === 'nav_start') (navStarts[e.id] ??= []).push(e.t);
    else if (e.kind === 'step_start') startMarks[e.id] = e.t;
    else if (e.kind === 'step_end' && startMarks[e.id] !== undefined) add(`step.${stepName(e.id)}.ms`, e.t - startMarks[e.id]);
    else if (e.kind === 'launched') {
      if (e.prewarm !== undefined) add('startup.prewarm', Number(e.prewarm));
      if (e.premain !== undefined) add('startup.pre_main', Number(e.premain));
      if (e.didfinish !== undefined) add('startup.did_finish_launching', Number(e.didfinish));
    } else if (['list_attached', 'list_first_row', 'list_filled'].includes(e.kind)) {
      // The list's own mount, from the native view tree: the list attached, its first row in the viewport, the viewport
      // covered by rows. First of each per launch; the second metric is relative to the JS host mounting, so the app's
      // own startup is out of it.
      const name = e.kind.replace('list_', '');
      if (!out.has(`list.${name}`)) {
        add(`list.${name}`, e.t);
        if (hostMounted >= 0) add(`list.${name}_after_host`, e.t - hostMounted);
      }
    } else if (e.kind === 'snapshot_replayed') {
      // 1 when the launch replayed a first-screen snapshot, 0 when it rendered normally (a miss or snapshots off).
      if (!out.has('startup.snapshot_replayed')) add('startup.snapshot_replayed', Number(e.id));
    } else if (['js_module_eval_end', 'nav_ready', 'host_mounted', 'ui_runtime_ready', 'content_appeared', 'splash_hidden', 'screen_interactive'].includes(e.kind)) {
      if (!out.has(`startup.${e.kind}`)) add(`startup.${e.kind}`, e.t);
      if (e.kind === 'host_mounted' && hostMounted < 0) hostMounted = e.t;
    } else if (e.kind === 'js_ready') {
      // JS's view of readiness is secondary: only the first one per id, for cold launches.
      if (!out.has(`js_ready.${e.id}`)) add(`js_ready.${e.id}`, e.t);
    } else if (['content_in_window', 'content_drawn', 'frame_committed'].includes(e.kind)) {
      const short = e.kind.replace('content_', '').replace('frame_', '');
      const lastDown = Math.max(-1, ...downs.filter(d => d <= e.t));
      const lastNav = Math.max(-1, ...(navStarts[e.id] ?? []).filter(d => d <= e.t));
      const base = Math.max(lastDown, lastNav);
      // A mark with no touch or navigation before it is a cold start: absolute time since process start.
      if (base < 0) {
        add(`tti.${e.id}.${short}`, e.t);
        if (short === 'committed' && lastResponse >= 0 && lastResponse <= e.t) add(`tti.${e.id}.after_data`, e.t - lastResponse);
      }
      else add(`nav.${e.id}.${short}`, e.t - base);
    } else if (e.kind === 'frames') {
      const n = stepName(e.label);
      for (const k of ['p50', 'p90', 'p99', 'max', 'over32', 'missed', 'n', 'shown']) add(`frames.${n}.${k}`, Number(e[k]));
      // jank: share of frames over the budget, comparable across refresh rates
      if (Number(e.n) > 0) add(`frames.${n}.jankPct`, (Number(e.missed) / Number(e.n)) * 100);
      // FPS over the window (frames the display actually drew per second) and the frame count for per-frame CPU
      if (Number(e.windowMs) > 0) add(`frames.${n}.fps`, (Number(e.n) / Number(e.windowMs)) * 1000);
      frameCounts[n] = Number(e.n);
    } else if (e.kind === 'cpu') {
      const n = stepName(e.label);
      for (const k of ['mainMs', 'jsMs', 'totalMs']) add(`cpu.${n}.${k}`, Number(e[k]));
      // CPU per drawn frame (ms): the UI thread, the JS thread and the whole process
      if (frameCounts[n] > 0) for (const k of ['mainMs', 'jsMs', 'totalMs']) add(`cpu.${n}.${k.replace('Ms', '')}PerFrame`, Number(e[k]) / frameCounts[n]);
    } else if (e.kind === 'blank') {
      const n = stepName(e.label);
      for (const k of ['samples', 'blankFrames', 'maxPx', 'px_frames', 'meanPct']) add(`blank.${n}.${k}`, Number(e[k]));
      if (Number(e.samples) > 0) add(`blank.${n}.blankFramePct`, (Number(e.blankFrames) / Number(e.samples)) * 100);
    } else if (e.kind === 'mem') {
      for (const k of ['pssKb', 'nativeKb', 'javaKb', 'footprintKb', 'heapKb', 'pssJavaKb', 'pssNativeKb', 'pssCodeKb', 'pssStackKb', 'pssGraphicsKb', 'pssOtherKb', 'pssSystemKb']) if (e[k] !== undefined) add(`mem.${stepName(e.label)}.${k}`, Number(e[k]));
    }
  }
  for (const p of parsed.progress) if (p.step) add(`js.${stepName(p.step)}.ms`, p.ms);
  for (const r of parsed.results) if (r.pointerLoad) for (const k of ['medianMs', 'p95Ms', 'maxMs', 'moves']) add(`pointer.${k}`, r.pointerLoad[k]);
  for (const [k, v] of Object.entries(extra)) add(k, v);
  return [...out.entries()].map(([metric, samples]) => ({metric, value: median(samples), samples}));
}

module.exports = {parseLines, buildMetrics, median, kv};
