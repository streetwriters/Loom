import {SOAK_ORDER, SUITES} from './definitions';
import './memorySuites';
import type {Step, Suite, Until} from './types';

import {sampleMemory} from '../bench/hermesHeap';
import {faults, arm, getLog, launchConfig, log, loomProfile, mark, need, nowMs, progress, result, windowStart, windowStop} from '../bench/probe';
import {eventCount, waitForEvent, emit} from '../bench/events';
import {callController} from '../bench/bridge';
import {goToScreen} from '../nav/registry';
import {SERVER} from '../config';
import {wsSubscribe} from '../ws';
import {useApp} from '../store';

let needId = 0;

function waitReady(id: string, timeoutMs = 60_000): Promise<void> {
  if (useApp.getState().ready[id]) {
    return Promise.resolve();
  }
  return waitForEvent(`ready:${id}`, eventCount(`ready:${id}`), timeoutMs);
}

async function waitUntil(until: Until | undefined, since: Record<string, number>) {
  if (!until) {
    return;
  }
  if ('ready' in until) {
    await waitReady(until.ready);
  } else if ('event' in until) {
    await waitForEvent(until.event, since[until.event] ?? 0, 60_000);
  } else {
    await new Promise<void>(r => setTimeout(r, until.ms));
  }
}

const TOUCH = new Set(['tap', 'longPress', 'fling', 'swipe', 'type', 'key']);

async function driver(step: Step) {
  const id = ++needId;
  // The ack comes back over the server's WebSocket once the host performed the touch.
  const acked = waitForEvent(`ack:${id}`, 0, 120_000);
  const payload: Record<string, unknown> = {...step};
  delete payload.measure;
  delete payload.until;
  delete payload.name;
  need({id, ...payload});
  if (launchConfig.platform === 'ios') {
    // The XCUITest driver cannot read the app's console, so it polls the server for requests.
    fetch(`${SERVER}/control/need`, {method: 'POST', body: JSON.stringify({id, ...payload})}).catch(() => {});
  }
  await acked;
}

function burn() {
  const t = Date.now();
  while (Date.now() - t < 8) {
    // CPU-bound JS work: busy mode separates JS-thread from main-thread modes.
  }
}

async function runStep(step: Step, path: string): Promise<void> {
  const name = step.name ?? `${step.action}${'target' in step && step.target ? `:${step.target}` : ''}`;
  const label = `${path}${name}`;
  const since: Record<string, number> = {};
  if (step.until && 'event' in step.until) {
    since[step.until.event] = eventCount(step.until.event);
  }
  if (step.action === 'repeat') {
    for (let i = 0; i < step.times; i++) {
      for (const s of step.steps) {
        await runStep(s, `${label}#${i}/`);
      }
    }
    return;
  }
  if (step.action === 'loopUntil') {
    const base = eventCount(step.event);
    for (let i = 0; i < step.max && eventCount(step.event) <= base; i++) {
      for (const s of step.steps) {
        await runStep(s, `${label}#${i}/`);
      }
    }
    return;
  }
  const m = step.measure;
  const touch = TOUCH.has(step.action);
  if (m?.nav && !('arm' in step && step.arm)) {
    arm(m.nav);
  }
  if ('arm' in step && step.arm) {
    arm(step.arm);
  }
  if (step.action === 'arm') {
    arm(step.target);
    return;
  }
  if (m?.frames) {
    windowStart(label, touch);
  }
  mark('step_start', label);
  switch (step.action) {
    case 'goto':
      goToScreen(step.target, step.params);
      break;
    case 'js': {
      const gcStats = () => {
        const s = (globalThis as any).HermesInternal?.getInstrumentedStats?.() ?? {};
        return `${s.js_numGCs}/${Math.round((s.js_gcTime ?? 0) * 1000)}ms/${Math.round((s.js_totalAllocatedBytes ?? 0) / 1024)}KB`;
      };
      const before = gcStats();
      faults(`${label}:before`);
      const t = nowMs();
      const out = await callController(step.controller, step.method, ...(step.args ?? []));
      const ms = nowMs() - t;
      faults(`${label}:after`);
      log(`[hostdump] hstep ${label} before=${before} after=${gcStats()}`);
      progress({step: label, ms, out: typeof out === 'number' ? out : undefined});
      break;
    }
    case 'server':
      await fetch(`${SERVER}/control/event`, {method: 'POST', body: JSON.stringify(step.event)});
      break;
    case 'wait':
      await new Promise<void>(r => setTimeout(r, step.ms));
      break;
    default:
      await driver(step);
  }
  await waitUntil(step.until, since);
  mark('step_end', label);
  if (m?.frames) {
    windowStop(label);
    loomProfile(label);
  }
  if (m?.memory) {
    await sampleMemory(label);
  }
}

export async function runSuite(spec: string): Promise<void> {
  const busy = spec.startsWith('busy:');
  const id = busy ? spec.slice(5) : spec;
  const suite: Suite | undefined = SUITES[id];
  if (!suite) {
    throw new Error(`unknown suite ${id}`);
  }
  wsSubscribe(msg => {
    if (msg.type === 'ack') {
      emit(`ack:${msg.id}`);
    }
  });
  let steps = suite.steps;
  if (id === 'soak') {
    steps = SOAK_ORDER.flatMap(s => SUITES[s].steps);
  }
  const timer = busy || suite.busy ? setInterval(burn, 50) : null;
  await sampleMemory('suite-start');
  try {
    for (const [i, step] of steps.entries()) {
      await runStep(step, `${i}:`);
      if (id === 'soak') {
        await sampleMemory(`soak-${i}`);
      }
    }
  } finally {
    if (timer) {
      clearInterval(timer);
    }
  }
  await sampleMemory('suite-end');
  result({suite: spec, ok: true, steps: steps.length});
  log('[bench] done');
  await flushLog();
}

/** iOS XCUITest runs collect the probe lines from the server (the console is not attached). */
async function flushLog() {
  if (launchConfig.platform !== 'ios') {
    return;
  }
  const lines = getLog();
  await fetch(`${SERVER}/control/log`, {method: 'POST', body: JSON.stringify({lines})}).catch(() => {});
}

/** Cold TTI: the app was launched into `screen`; wait for its ready mark, settle, report. */
export async function runTti(screen: string): Promise<void> {
  await waitReady(screen);
  await new Promise<void>(r => setTimeout(r, 1500));
  await sampleMemory('tti');
  result({suite: 'tti', screen, ok: true});
  log('[bench] done');
}
