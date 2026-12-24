import {SUITES} from './definitions';
import type {Step, Suite} from './types';

const CYCLES = 5;

function cycles(kind: 'view' | 'text' | 'none'): Step[] {
  const reset: Step = {action: 'js', controller: 'commits', method: 'reset1k', args: [2500], name: 'unmounted-0', measure: {memory: true}};
  const steps: Step[] = [reset];
  for (let i = 1; i <= CYCLES; i++) {
    const mount: Step =
      kind === 'none'
        ? {action: 'js', controller: 'commits', method: 'reset1k', args: [2500], name: `mounted-${i}`, measure: {memory: true}}
        : {action: 'js', controller: 'commits', method: 'mount1k', args: kind === 'text' ? [kind, 250] : [kind], name: `mounted-${i}`, measure: {memory: true}};
    steps.push(mount);
    steps.push({...reset, name: `unmounted-${i}`});
  }
  return steps;
}

/** 1,000 cells mounted and unmounted five times; every sample waits for the mount to be applied and drawn, then collects. The control runs the same steps without mounting. */
export const MEMORY_SUITES: Record<string, Suite> = {
  'mem-mount-view': {id: 'mem-mount-view', description: 'Memory with 1,000 plain Views mounted and unmounted, five cycles.', start: 'commits', steps: cycles('view')},
  'mem-mount-text': {id: 'mem-mount-text', description: 'Memory with 1,000 Text nodes mounted in four commits and unmounted, five cycles.', start: 'commits', steps: cycles('text')},
  'mem-control': {id: 'mem-control', description: 'The memory cycle without mounting anything.', start: 'commits', steps: cycles('none')},
};

function mounts(kind: 'view' | 'text', count: number): Step[] {
  const steps: Step[] = [];
  for (let i = 1; i <= count; i++) {
    steps.push({action: 'js', controller: 'commits', method: 'reset1k', name: `reset-${i}`});
    steps.push({action: 'js', controller: 'commits', method: 'mount1k', args: [kind], name: `mount1k-${kind}-${i}`, until: {ms: 2500}, measure: {frames: true}});
  }
  return steps;
}

/** The same mount as synth-mount-text, ten times: is a difference between two builds a one-time shift or a cost. */
MEMORY_SUITES['synth-mount-text-10'] = {id: 'synth-mount-text-10', description: 'Ten 1,000-Text mounts.', start: 'commits', steps: mounts('text', 10)};

Object.assign(SUITES, MEMORY_SUITES);
