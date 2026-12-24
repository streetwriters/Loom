// Side-effect import, evaluated at startup: Metro inlines the other imports of this module (profiling builds only use it).
import './bench/phase';
import {useEffect} from 'react';
import {launchConfig, log, mark} from './bench/probe';
import {runSuite, runTti} from './suites/runner';
import {SCREEN_IDS} from './nav/registry';
import {syncNotes} from './db';

/** Starts whatever the launch asked for (`suite` or just a `screen` for cold TTI) once navigation is up. */
export function BenchHost({initial}: {initial: string}) {
  useEffect(() => {
    const spec = launchConfig.suite;
    mark('host_mounted', initial);
    const g = globalThis as {nativeFabricUIManager?: {loomSettings?: {jsRenderer?: string; jsFold?: boolean; profileWorker?: boolean}; loomCommitStats?: () => unknown[]}; __loomProfile?: unknown; __LOOM_PROFILE?: unknown};
    // Which JS renderer this run uses; `loomProfile` exists only when the Loom one runs in a profiling build.
    log(`[bench] hermes ${JSON.stringify(Object.keys((globalThis as {HermesInternal?: object}).HermesInternal ?? {}))}`);
    log(`[bench] js-renderer ${g.nativeFabricUIManager?.loomSettings?.jsRenderer ?? 'n/a'} jsFold=${String(g.nativeFabricUIManager?.loomSettings?.jsFold)} loomProfile=${typeof g.__loomProfile} profileMarker=${String(g.__LOOM_PROFILE)} profileWorker=${String(g.nativeFabricUIManager?.loomSettings?.profileWorker)} loomCommits=${g.nativeFabricUIManager?.loomCommitStats?.().length}`);
    (async () => {
      try {
        if (spec === 'prime') {
          await syncNotes();
        }
        if (launchConfig.listScroll) return;
        if (!spec || spec.startsWith('tti')) {
          if (launchConfig.screen) {
            await runTti(initial);
          }
          return;
        }
        await runSuite(spec);
      } catch (e) {
        log(`[bench] error ${String(e)}`);
      }
    })();
  }, [initial]);
  return null;
}

export const KNOWN_SCREENS = SCREEN_IDS;
