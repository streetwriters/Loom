import {log, memory} from './probe';

const wait = (ms: number) => new Promise<void>(r => setTimeout(r, ms));
const frames = () => new Promise<void>(r => requestAnimationFrame(() => requestAnimationFrame(() => r())));

function counters(g: any): string {
  try {
    const c = g.nativeFabricUIManager?.loomMemoryCounters?.();
    return c ? `${c.views}/${c.nodes}/${c.pooledViews}` : '';
  } catch {
    return '';
  }
}

/** Waits until the mount is applied and drawn and Loom's node/view counts stop changing, then samples after a collection. */
export async function sampleMemory(label: string) {
  const g = globalThis as any;
  await frames();
  await wait(1000);
  let last = counters(g);
  for (let i = 0; i < 20; i++) {
    await wait(300);
    const now = counters(g);
    if (now === last) {
      break;
    }
    last = now;
  }
  try { g.gc?.(); } catch {}
  await wait(500);
  memory(label);
  const hermes = g.HermesInternal;
  const stats = hermes?.getInstrumentedStats?.() ?? {};
  const props = hermes?.getRuntimeProperties?.() ?? {};
  const c = g.nativeFabricUIManager?.loomMemoryCounters?.();
  if (c) log(`[hostdump] loomcounters label=${label} ${JSON.stringify(c)}`);
  log(`[hostdump] hermes label=${label} ${JSON.stringify({stats, props, gc: typeof g.gc})}`);
}
