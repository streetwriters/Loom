import {create} from 'zustand';
import {createJSONStorage, persist} from 'zustand/middleware';
import {createMMKV} from 'react-native-mmkv';
import {LoomSnapshot} from '@react-native-loom/startup';
import {Platform} from 'react-native';
import {mark} from './bench/probe';

// MMKV is read synchronously before the first render (persisted session and settings), as in real
// apps. Everything under `session` survives launches.
export const storage = createMMKV({id: 'loom-bench'});

const mmkvStorage = createJSONStorage(() => ({
  getItem: (k: string) => storage.getString(k) ?? null,
  setItem: (k: string, v: string) => storage.set(k, v),
  removeItem: (k: string) => storage.remove(k),
}));

type State = {
  theme: 'light' | 'dark';
  recentSearches: string[];
  settings: Record<string, boolean | number | string>;
  user: {id: number; name: string} | null;
  setTheme: (t: 'light' | 'dark') => void;
  addRecent: (q: string) => void;
  setSetting: (k: string, v: boolean | number | string) => void;
};

export const useSession = create<State>()(
  persist(
    set => ({
      theme: 'light',
      recentSearches: [],
      settings: {},
      user: {id: 1, name: 'Ava Khan'},
      setTheme: theme => set({theme}),
      addRecent: q =>
        set(s => ({recentSearches: [q, ...s.recentSearches.filter(x => x !== q)].slice(0, 8)})),
      setSetting: (k, v) => set(s => ({settings: {...s.settings, [k]: v}})),
    }),
    {name: 'session', storage: mmkvStorage},
  ),
);

// Which screens have their first meaningful content laid out, and whether the splash is gone.
type Ready = {
  splashHidden: boolean;
  ready: Record<string, boolean>;
  markReady: (id: string) => void;
  unready: (id: string) => void;
  hideSplash: () => void;
  selection: number[];
  toggleSelect: (id: number) => void;
  clearSelection: () => void;
  toasts: {id: number; text: string}[];
  toast: (text: string) => void;
};
let toastId = 0;
let replayMarked = false;
export const useApp = create<Ready>((set, get) => ({
  // A replayed screen is already on display: the JS splash must not render over it (and its first render
  // must match the replayed tree, which has no splash).
  splashHidden: LoomSnapshot.isReplayed(),
  ready: {},
  markReady: id => set(s => (s.ready[id] ? s : {ready: {...s.ready, [id]: true}})),
  unready: id =>
    set(s => {
      if (!s.ready[id]) {
        return s;
      }
      const ready = {...s.ready};
      delete ready[id];
      return {ready};
    }),
  hideSplash: () => {
    if (!replayMarked) {
      // Once per launch, whichever path hid the splash (a replay starts with it hidden).
      replayMarked = true;
      mark('snapshot_replayed', LoomSnapshot.isReplayed() ? '1' : '0');
    }
    if (get().splashHidden) {
      return; // a replay hid it natively, or the first laid-out row did; the screen's ready effect calls again
    }
    set({splashHidden: true});
    // Android: the splash goes away here when no replay hid it (iOS marks it natively, on the frame it
    // is gone). A replayed launch was marked by the native first-frame hook.
    if (Platform.OS === 'android' && !LoomSnapshot.isReplayed()) {
      mark('splash_hidden');
    }
    // The native splash (react-native-bootsplash) is kept up from launch; hide it here so both the
    // replayed path and the normal path dismiss it at the same moment the JS splash goes away.
    try {
      // eslint-disable-next-line @typescript-eslint/no-var-requires
      const BootSplash = require('react-native-bootsplash');
      // Only the miss/OFF path reaches here without the native hide having run: a fade is fine
      // there. On a replayed launch the native hook already hid the splash without one.
      BootSplash?.hide?.({fade: true});
    } catch {}
  },
  selection: [],
  toggleSelect: id =>
    set(s => ({selection: s.selection.includes(id) ? s.selection.filter(x => x !== id) : [...s.selection, id]})),
  clearSelection: () => set({selection: []}),
  toasts: [],
  toast: text => {
    const id = ++toastId;
    set(s => ({toasts: [...s.toasts, {id, text}]}));
    setTimeout(() => set(s => ({toasts: s.toasts.filter(t => t.id !== id)})), 1800);
  },
}));
