import type {Step, Suite} from './types';

const openMenu: Step = {action: 'tap', target: 'menu', until: {ms: 450}};

const NAV_SCREENS = ['home-legend', 'feed-detail', 'chats', 'chat-thread', 'shop', 'product', 'search', 'notes', 'editor', 'reader', 'dashboard', 'calendar', 'settings', 'profile', 'media', 'sheets', 'onboarding', 'map', 'stress-mount'];

export const SUITES: Record<string, Suite> = {
  prime: {id: 'prime', description: 'Populates caches (SQLite, MMKV, image cache) and exits; not measured.', start: 'notes', steps: [{action: 'wait', ms: 4000}]},

  'nav-tti': {
    id: 'nav-tti',
    description: 'From home, open each screen from JavaScript and return (warm navigation TTI, no touches).',
    start: 'home',
    steps: NAV_SCREENS.flatMap<Step>(id => [
      {action: 'goto', target: id, until: {ready: id}, measure: {nav: id}, name: `nav-${id}`},
      {action: 'wait', ms: 800},
      {action: 'goto', target: 'home', until: {ms: 800}, name: 'back-home'},
    ]),
  },

  // Per-commit benchmarks (bench/commits.js): scripted from JS, one controller call per scenario.
  'commits-legend': {
    id: 'commits-legend',
    description: 'Step-scroll a Legend List of realistic rows; every step recycles containers.',
    start: 'commits',
    steps: [{action: 'js', controller: 'commits', method: 'scroll', args: ['legend', 60, 300], name: 'legend-scroll', measure: {frames: true}}],
  },
  'commits-flat': {
    id: 'commits-flat',
    description: 'Step-scroll a FlatList of the same rows; every step mounts rows.',
    start: 'commits',
    steps: [{action: 'js', controller: 'commits', method: 'scroll', args: ['flat', 60, 300], name: 'flat-scroll', measure: {frames: true}}],
  },
  'commits-burst': {
    id: 'commits-burst',
    description: 'Update 100 rows at once, 40 times: a couple of props and a style change per row.',
    start: 'commits',
    steps: [{action: 'js', controller: 'commits', method: 'burst', args: [40], name: 'update-burst', until: {ms: 1000}, measure: {frames: true}}],
  },
  'commits-burst-hold': {
    id: 'commits-burst-hold',
    description: 'commits-burst, leaving the final state on screen (for screenshots).',
    start: 'commits',
    steps: [{action: 'js', controller: 'commits', method: 'burst', args: [41, true], name: 'update-burst-hold'}, {action: 'wait', ms: 20000}],
  },
  'commits-heavy': {
    id: 'commits-heavy',
    description: 'Mount a large dashboard-like screen from nothing: the first mount is cold, the next ones warm.',
    start: 'commits',
    steps: [{action: 'js', controller: 'commits', method: 'heavy', args: [6], name: 'heavy-mount', measure: {frames: true}}],
  },

  // Loom signals versus React state for the same visible change (screens/signalsCost.tsx). The controller
  // opens a native probe window around the writes of each (case, arm); the window's JS thread and UI
  // thread CPU and frames are the numbers (bench/signals-cost.js reports them).
  'signals-cost': {
    id: 'signals-cost',
    description: 'One write per frame for 150 frames: React state vs Loom signal (JS commit) vs native signal, per case.',
    start: 'signals-cost',
    steps: [
      {action: 'js', controller: 'signalsCost', method: 'run', args: ['leaf', 'idle', 150], name: 'sc-leaf-idle'},
      ...(['leaf', 'siblings50', 'list200', 'style', 'parent'] as const).flatMap<Step>(id =>
        (['react', 'loom', 'native'] as const).map<Step>(arm => ({action: 'js', controller: 'signalsCost', method: 'run', args: [id, arm, 150], name: `sc-${id}-${arm}`})),
      ),
    ],
  },

  // Control for the leaf UI thread difference: Loom with and without extra JS thread load, around React.
  'signals-cost-burn': {
    id: 'signals-cost-burn',
    description: 'leaf: loom, loomburn (loom + 3.5 ms of JS thread load), react, loom, loomburn.',
    start: 'signals-cost',
    steps: [
      {action: 'js', controller: 'signalsCost', method: 'run', args: ['leaf', 'idle', 150], name: 'sc-leaf-idle'},
      {action: 'js', controller: 'signalsCost', method: 'run', args: ['leaf', 'loom', 150], name: 'sc-leaf-loom'},
      {action: 'js', controller: 'signalsCost', method: 'run', args: ['leaf', 'loomburn', 150], name: 'sc-leaf-loomburn'},
      {action: 'js', controller: 'signalsCost', method: 'run', args: ['leaf', 'react', 150], name: 'sc-leaf-react'},
      {action: 'js', controller: 'signalsCost', method: 'run', args: ['leaf', 'loom', 150, '2'], name: 'sc-leaf-loom2'},
      {action: 'js', controller: 'signalsCost', method: 'run', args: ['leaf', 'loomburn', 150, '2'], name: 'sc-leaf-loomburn2'},
    ],
  },

  // One case and arm for 600 frames, for an external profiler (simpleperf) to count instructions over: the
  // controller mounts, then writes once per frame, so seconds 1.5 to 9 are all writes.
  ...Object.fromEntries(
    (['leaf', 'siblings50', 'list200'] as const).flatMap(id =>
      (['react', 'loom', 'native'] as const).map(arm => [
        `sc-instr-${id}-${arm}`,
        {
          id: `sc-instr-${id}-${arm}`,
          description: `${id}, ${arm}: 600 frames of one write each, no measurement windows around other work.`,
          start: 'signals-cost',
          steps: [{action: 'js', controller: 'signalsCost', method: 'run', args: [id, arm, 600], name: `sc-${id}-${arm}`}],
        },
      ]),
    ),
  ),

  // Retained heap per bound view after a full GC (the `[bench] sigcost` lines), without the timing runs.
  'sc-heap': {
    id: 'sc-heap',
    description: 'leaf idle, then leaf and list200 for react and loom, 30 frames each: heap per bound view.',
    start: 'signals-cost',
    steps: [
      {action: 'js', controller: 'signalsCost', method: 'run', args: ['leaf', 'idle', 30], name: 'sc-leaf-idle'},
      ...(['leaf', 'list200'] as const).flatMap<Step>(id =>
        (['react', 'loom'] as const).map<Step>(arm => ({action: 'js', controller: 'signalsCost', method: 'run', args: [id, arm, 30], name: `sc-${id}-${arm}`})),
      ),
      {action: 'js', controller: 'signalsCost', method: 'heapParts', name: 'sc-parts'},
      // The same Loom leaf again: what the first one paid once (module initialisation) is not paid twice.
      {action: 'js', controller: 'signalsCost', method: 'run', args: ['leaf', 'loom', 30, '2'], name: 'sc-leaf-loom2'},
      {action: 'js', controller: 'signalsCost', method: 'run', args: ['leaf', 'react', 30, '2'], name: 'sc-leaf-react2'},
    ],
  },

  // The parent case alone, for a re-run after a change that only touches how a tick that renders and writes is sent.
  'signals-cost-parent': {
    id: 'signals-cost-parent',
    description: 'parent case only: react, loom, native.',
    start: 'signals-cost',
    steps: [
      {action: 'js', controller: 'signalsCost', method: 'run', args: ['leaf', 'idle', 150], name: 'sc-leaf-idle'},
      ...(['react', 'loom', 'native'] as const).map<Step>(arm => ({action: 'js', controller: 'signalsCost', method: 'run', args: [arm === 'react' ? 'parent' : 'parent', arm, 150], name: `sc-parent-${arm}`})),
    ],
  },

  // The cases whose UI thread time needs a drift check: React and Loom back to back, A B A B (names carry the pass).
  'signals-cost-ab': {
    id: 'signals-cost-ab',
    description: 'leaf and siblings50: react, loom, react, loom, one write per frame for 150 frames.',
    start: 'signals-cost',
    steps: [
      {action: 'js', controller: 'signalsCost', method: 'run', args: ['leaf', 'idle', 150], name: 'sc-leaf-idle'},
      ...(['leaf', 'siblings50'] as const).flatMap<Step>(id =>
        (['react', 'loom', 'react', 'loom'] as const).map<Step>((arm, pass) => ({action: 'js', controller: 'signalsCost', method: 'run', args: [id, arm, 150, pass < 2 ? '' : '2'], name: `sc-${id}-${arm}${pass < 2 ? '' : '2'}`})),
      ),
    ],
  },

  // The window of a step stays open after its JavaScript ends (`until`), so views mounted from another thread count.
  // Synthetic per-commit scenarios (screens/commits.tsx): 1,000 cells, each step waits for the last
  // cell (or measure), so a step time is the work itself; setup steps are unmeasured.

  'synth-mount-view': {
    id: 'synth-mount-view',
    description: 'Mount 1,000 plain Views: cold, then two warm mounts.',
    start: 'commits',
    steps: [
      {action: 'js', controller: 'commits', method: 'reset1k', name: 'reset-1'},
      {action: 'js', controller: 'commits', method: 'mount1k', args: ['view'], name: 'mount1k-view-cold', until: {ms: 2500}, measure: {frames: true}},
      {action: 'js', controller: 'commits', method: 'reset1k', name: 'reset-2'},
      {action: 'js', controller: 'commits', method: 'mount1k', args: ['view'], name: 'mount1k-view-warm1', until: {ms: 2500}, measure: {frames: true}},
      {action: 'js', controller: 'commits', method: 'reset1k', name: 'reset-3'},
      {action: 'js', controller: 'commits', method: 'mount1k', args: ['view'], name: 'mount1k-view-warm2', until: {ms: 2500}, measure: {frames: true}},
    ],
  },

  'synth-mount-text': {
    id: 'synth-mount-text',
    description: 'Mount 1,000 Text nodes: cold, then two warm mounts.',
    start: 'commits',
    steps: [
      {action: 'js', controller: 'commits', method: 'reset1k', name: 'reset-1'},
      {action: 'js', controller: 'commits', method: 'mount1k', args: ['text'], name: 'mount1k-text-cold', until: {ms: 2500}, measure: {frames: true}},
      {action: 'js', controller: 'commits', method: 'reset1k', name: 'reset-2'},
      {action: 'js', controller: 'commits', method: 'mount1k', args: ['text'], name: 'mount1k-text-warm1', until: {ms: 2500}, measure: {frames: true}},
      {action: 'js', controller: 'commits', method: 'reset1k', name: 'reset-3'},
      {action: 'js', controller: 'commits', method: 'mount1k', args: ['text'], name: 'mount1k-text-warm2', until: {ms: 2500}, measure: {frames: true}},
    ],
  },

  'synth-update-props': {
    id: 'synth-update-props',
    description: 'Update the props of 1,000 Views (background and opacity), 20 steps.',
    start: 'commits',
    steps: [
      {action: 'js', controller: 'commits', method: 'prepare1k', args: ['props'], name: 'prepare'},
      {action: 'js', controller: 'commits', method: 'update1k', args: [20], name: 'update1k-props', until: {ms: 1000}, measure: {frames: true}},
      {action: 'js', controller: 'commits', method: 'reset1k', name: 'reset-1'},
    ],
  },

  'synth-update-text': {
    id: 'synth-update-text',
    description: 'Update the unique text of 1,000 Text nodes, 20 steps.',
    start: 'commits',
    steps: [
      {action: 'js', controller: 'commits', method: 'prepare1k', args: ['text-unique'], name: 'prepare'},
      {action: 'js', controller: 'commits', method: 'update1k', args: [20], name: 'update1k-text-unique', until: {ms: 1000}, measure: {frames: true}},
      {action: 'js', controller: 'commits', method: 'reset1k', name: 'reset-1'},
    ],
  },

  'synth-update-resize': {
    id: 'synth-update-resize',
    description: 'Change the width of 1,000 Text nodes (same text), 20 steps.',
    start: 'commits',
    steps: [
      {action: 'js', controller: 'commits', method: 'prepare1k', args: ['resize'], name: 'prepare'},
      {action: 'js', controller: 'commits', method: 'update1k', args: [20], name: 'update1k-resize', until: {ms: 1000}, measure: {frames: true}},
      {action: 'js', controller: 'commits', method: 'reset1k', name: 'reset-1'},
    ],
  },

  'synth-measure-effect': {
    id: 'synth-measure-effect',
    description: 'Mount 50 cells that call measure() in a layout effect (the reader wait we traced).',
    start: 'commits',
    steps: [
      {action: 'js', controller: 'commits', method: 'reset1k', name: 'reset-1'},
      {action: 'js', controller: 'commits', method: 'measureEffect', args: [50], name: 'measure-effect', until: {ms: 2500}, measure: {frames: true}},
      {action: 'js', controller: 'commits', method: 'reset1k', name: 'reset-2'},
    ],
  },

  // LoomList vs Legend List on heavy rows (bench/run.js variants list-loom, list-legend, list-stock). Frame, CPU and
  // blank windows around each step. A fast fling is a quarter of a second over 70% of the screen; a normal one is the
  // runner's default. The blank sampler (BenchProbe) reads the list with nativeID bench-list in every window.
  'll-feed': {
    id: 'll-feed',
    description: 'Heavy feed posts: settle, normal flings, fast flings down and back up, a long continuous fling burst.',
    start: 'll-feed',
    steps: [
      {action: 'wait', ms: 1500},
      {action: 'repeat', times: 6, steps: [{action: 'fling', dir: 'up', until: {ms: 700}, measure: {frames: true}, name: 'fling-normal'}]},
      {action: 'repeat', times: 6, steps: [{action: 'fling', dir: 'up', span: 0.7, ms: 60, until: {ms: 700}, measure: {frames: true}, name: 'fling-fast'}]},
      {action: 'fling', dir: 'up', count: 14, gapMs: 120, span: 0.7, ms: 60, until: {ms: 1500}, measure: {frames: true}, name: 'burst-fast'},
      {action: 'fling', dir: 'down', count: 14, gapMs: 120, span: 0.7, ms: 60, until: {ms: 1500}, measure: {frames: true}, name: 'burst-back'},
    ],
  },
  'll-chat': {
    id: 'll-chat',
    description: 'Long chat opened at the newest message: scroll back through history with normal, fast and burst flings.',
    start: 'll-chat',
    steps: [
      {action: 'wait', ms: 1500},
      {action: 'repeat', times: 6, steps: [{action: 'fling', dir: 'down', until: {ms: 700}, measure: {frames: true}, name: 'fling-normal'}]},
      {action: 'repeat', times: 6, steps: [{action: 'fling', dir: 'down', span: 0.7, ms: 60, until: {ms: 700}, measure: {frames: true}, name: 'fling-fast'}]},
      {action: 'fling', dir: 'down', count: 14, gapMs: 120, span: 0.7, ms: 60, until: {ms: 1500}, measure: {frames: true}, name: 'burst-fast'},
      {action: 'fling', dir: 'up', count: 14, gapMs: 120, span: 0.7, ms: 60, until: {ms: 1500}, measure: {frames: true}, name: 'burst-back'},
    ],
  },

  // LoomList v2 with stateful rows (src/screens/llstate.tsx): item-scoped signals, a store mapped into the data,
  // neighbour grouping. The same steps as ll-feed / ll-chat, so the numbers compare across the two.
  'll-state-feed': {
    id: 'll-state-feed',
    description: 'Stateful feed posts (like, expand, follow from a store, day headers): flings, fast flings, bursts.',
    start: 'll-state-feed',
    steps: [
      {action: 'wait', ms: 1500},
      {action: 'repeat', times: 6, steps: [{action: 'fling', dir: 'up', until: {ms: 700}, measure: {frames: true}, name: 'fling-normal'}]},
      {action: 'repeat', times: 6, steps: [{action: 'fling', dir: 'up', span: 0.7, ms: 60, until: {ms: 700}, measure: {frames: true}, name: 'fling-fast'}]},
      {action: 'fling', dir: 'up', count: 14, gapMs: 120, span: 0.7, ms: 60, until: {ms: 1500}, measure: {frames: true}, name: 'burst-fast'},
      {action: 'fling', dir: 'down', count: 14, gapMs: 120, span: 0.7, ms: 60, until: {ms: 1500}, measure: {frames: true}, name: 'burst-back'},
    ],
  },
  'll-state-chat': {
    id: 'll-state-chat',
    description: 'Stateful chat (reactions per message, read receipts from a store, grouped runs) opened at the newest message.',
    start: 'll-state-chat',
    steps: [
      {action: 'wait', ms: 1500},
      {action: 'repeat', times: 6, steps: [{action: 'fling', dir: 'down', until: {ms: 700}, measure: {frames: true}, name: 'fling-normal'}]},
      {action: 'repeat', times: 6, steps: [{action: 'fling', dir: 'down', span: 0.7, ms: 60, until: {ms: 700}, measure: {frames: true}, name: 'fling-fast'}]},
      {action: 'fling', dir: 'down', count: 14, gapMs: 120, span: 0.7, ms: 60, until: {ms: 1500}, measure: {frames: true}, name: 'burst-fast'},
      {action: 'fling', dir: 'up', count: 14, gapMs: 120, span: 0.7, ms: 60, until: {ms: 1500}, measure: {frames: true}, name: 'burst-back'},
    ],
  },

  'pressable-list': {
    id: 'pressable-list',
    description: '200 function-style Pressables: mount, parent re-render, then idle.',
    start: 'pressable-list',
    steps: [{action: 'wait', ms: 6000}],
  },

  'pointer-load': {
    id: 'pointer-load',
    description: 'A pointer-move handler under a 50 ms re-render of 300 rows: ten swipes across it, then the handler lag.',
    start: 'pointer-load',
    steps: [
      {action: 'wait', ms: 2000},
      {action: 'repeat', times: 5, steps: [
        {action: 'swipe', target: 'ptr', dir: 'right', ms: 500, until: {ms: 700}},
        {action: 'swipe', target: 'ptr', dir: 'left', ms: 500, until: {ms: 700}},
      ]},
      {action: 'wait', ms: 3000},
    ],
  },

  feed: {
    id: 'feed',
    description: 'Load 500 posts upfront, then 5 fast flings down and 5 back up (frames and blanks).',
    start: 'home',
    steps: [
      {action: 'js', controller: 'feed', method: 'load', args: [500], until: {ms: 1500}, name: 'load-500'},
      {action: 'repeat', times: 5, steps: [{action: 'fling', dir: 'up', span: 0.7, until: {ms: 900}, measure: {frames: true}, name: 'fling-down'}]},
      {action: 'repeat', times: 5, steps: [{action: 'fling', dir: 'down', span: 0.7, until: {ms: 900}, measure: {frames: true}, name: 'fling-up'}]},
    ],
  },

  chat: {
    id: 'chat',
    description: 'Open a thread, receive 200 messages at 10/s, send 20 with the keyboard up, page back through history.',
    start: 'chats',
    steps: [
      {action: 'tap', target: 'chat-3', arm: 'chat-thread', until: {ready: 'chat-thread'}, measure: {nav: 'chat-thread'}, name: 'open-thread'},
      {action: 'server', event: {type: 'stream', stream: 'chat', chatId: 3, rate: 10, count: 200, atMs: 0}},
      {action: 'wait', ms: 21_000, measure: {frames: true}, name: 'receive-200'},
      {action: 'tap', target: 'composer', until: {ms: 1200}, name: 'focus-composer'},
      {action: 'repeat', times: 20, steps: [{action: 'type', target: 'composer', text: 'hello', delayMs: 40, until: {ms: 150}}, {action: 'tap', target: 'send', until: {event: 'chat-sent'}, measure: {frames: true}, name: 'send'}]},
      {action: 'js', controller: 'chat', method: 'loadOlder', args: [3], until: {ms: 800}, measure: {frames: true}, name: 'history-3-pages'},
    ],
  },

  search: {
    id: 'search',
    description: 'Type 3 queries (12 chars, one key per 120 ms), open a result, go back.',
    start: 'search',
    steps: [
      {action: 'tap', target: 'search-input', until: {ms: 800}},
      {action: 'repeat', times: 3, steps: [
        {action: 'type', text: 'abcdefghijkl', delayMs: 120, until: {ms: 600}, measure: {frames: true}, name: 'type-query'},
        {action: 'key', key: 'delete', count: 12, gapMs: 40, until: {ms: 400}},
      ]},
      {action: 'type', text: 'nordic', delayMs: 120, until: {ms: 600}},
      {action: 'tap', target: 'search-results', until: {ms: 500}},
      {action: 'key', key: 'back', until: {ms: 800}},
    ],
  },

  shop: {
    id: 'shop',
    description: 'Browse the grid, apply filters, open 5 products, swipe their carousels.',
    start: 'shop',
    steps: [
      {action: 'fling', dir: 'up', count: 3, gapMs: 600, until: {ms: 1200}, measure: {frames: true}, name: 'browse'},
      {action: 'tap', target: 'filter-Audio', until: {ms: 700}, measure: {frames: true}, name: 'filter-on'},
      {action: 'tap', target: 'filter-Audio', until: {ms: 700}, measure: {frames: true}, name: 'filter-off'},
      {action: 'repeat', times: 5, steps: [
        {action: 'js', controller: 'shop', method: 'scrollToTop', until: {ms: 300}},
        {action: 'tap', target: 'product-1', arm: 'product', until: {ready: 'product'}, measure: {nav: 'product'}, name: 'open-product'},
        {action: 'swipe', dir: 'left', target: 'carousel', until: {ms: 700}, measure: {frames: true}, name: 'carousel-swipe'},
        {action: 'key', key: 'back', until: {ms: 900}},
        {action: 'fling', dir: 'up', until: {ms: 700}},
      ]},
    ],
  },

  notes: {
    id: 'notes',
    description: 'Open the sidebar, switch the three hidden panes twice, tap a row in each, multi-select 20 rows.',
    start: 'notes',
    steps: [
      openMenu,
      {action: 'tap', target: 'side-tab-1', until: {ms: 400}, name: 'side-notebooks'},
      {action: 'tap', target: 'side-tab-2', until: {ms: 400}, name: 'side-tags'},
      {action: 'tap', target: 'side-tab-0', until: {ms: 400}, name: 'side-screens'},
      {action: 'key', key: 'back', until: {ms: 500}},
      {action: 'repeat', times: 2, steps: [
        {action: 'tap', target: 'pane-1', until: {event: 'pane:1'}, measure: {frames: true}, name: 'pane-notebooks'},
        {action: 'tap', target: 'note-1-0', until: {ms: 600}, name: 'tap-row'},
        {action: 'key', key: 'back', until: {ms: 600}},
        {action: 'tap', target: 'pane-2', until: {event: 'pane:2'}, measure: {frames: true}, name: 'pane-tags'},
        {action: 'tap', target: 'note-2-0', until: {ms: 600}},
        {action: 'key', key: 'back', until: {ms: 600}},
        {action: 'tap', target: 'pane-0', until: {event: 'pane:0'}, measure: {frames: true}, name: 'pane-notes'},
      ]},
      {action: 'longPress', target: 'note-0-0', ms: 600, until: {ms: 500}, measure: {frames: true}, name: 'enter-select'},
      {action: 'repeat', times: 19, steps: [{action: 'swipe', dir: 'up', target: 'pane-view-0', ms: 60, until: {ms: 100}}]},
    ],
  },

  editor: {
    id: 'editor',
    description: 'Type 500 characters, toggle the WebView preview, undo 50 times.',
    start: 'editor',
    steps: [
      {action: 'tap', target: 'editor-input', until: {ms: 900}},
      {action: 'repeat', times: 10, steps: [{action: 'type', text: 'The quick brown fox jumps over the lazy dog 12345', delayMs: 20, until: {ms: 150}, measure: {frames: true}, name: 'typing'}]},
      {action: 'tap', target: 'toggle-preview', until: {event: 'preview-loaded'}, measure: {frames: true}, name: 'preview-on'},
      {action: 'tap', target: 'toggle-preview', until: {ms: 700}, name: 'preview-off'},
      {action: 'repeat', times: 50, steps: [{action: 'tap', target: 'undo', until: {ms: 60}}]},
    ],
  },

  reader: {
    id: 'reader',
    description: 'Open the long article, jump to 5 headings, scroll to the end.',
    start: 'reader',
    steps: [
      {action: 'repeat', times: 5, steps: [{action: 'js', controller: 'reader', method: 'jumpTo', args: [3], until: {ms: 700}, measure: {frames: true}, name: 'jump-heading'}]},
      {action: 'fling', dir: 'up', count: 8, gapMs: 500, until: {ms: 1000}, measure: {frames: true}, name: 'scroll-to-end'},
    ],
  },

  sheets: {
    id: 'sheets',
    description: 'Long-press 10 rows to open the sheet, drag it, close; open/close a Modal 10 times.',
    start: 'sheets',
    steps: [
      {action: 'repeat', times: 10, steps: [
        {action: 'longPress', target: 'sheet-row-2', arm: 'sheet', ms: 550, until: {event: 'sheet-open'}, measure: {nav: 'sheet', frames: true}, name: 'open-sheet'},
        {action: 'swipe', dir: 'up', ms: 250, until: {ms: 400}, name: 'drag-sheet'},
        {action: 'key', key: 'back', until: {event: 'sheet-closed'}, name: 'close-sheet'},
      ]},
      {action: 'repeat', times: 10, steps: [
        {action: 'tap', target: 'open-modal', arm: 'modal', until: {event: 'modal-open'}, measure: {nav: 'modal', frames: true}, name: 'open-modal'},
        {action: 'tap', target: 'close-modal', until: {event: 'modal-closed'}, name: 'close-modal'},
        {action: 'wait', ms: 300},
      ]},
    ],
  },

  dashboard: {
    id: 'dashboard',
    description: 'Run for 20 s with counters ticking every 100 ms and charts updating every second.',
    start: 'dashboard',
    steps: [
      {action: 'js', controller: 'dashboard', method: 'start', args: [100], until: {ms: 200}},
      {action: 'wait', ms: 20_000, measure: {frames: true}, name: 'live-20s'},
    ],
  },

  'balls-reanimated': {
    id: 'balls-reanimated',
    description: '300 bouncing circles animated with Reanimated: settle, then 10 s of frame and CPU measurement.',
    start: 'anim-balls',
    steps: [
      {action: 'wait', ms: 3000},
      {action: 'wait', ms: 10_000, measure: {frames: true}, name: 'live-10s'},
    ],
  },

  'balls-core': {
    id: 'balls-core',
    description: 'The same 300 circles animated with React Native Animated (native driver): settle, then 10 s of measurement.',
    start: 'anim-balls-core',
    steps: [
      {action: 'wait', ms: 3000},
      {action: 'wait', ms: 10_000, measure: {frames: true}, name: 'live-10s'},
    ],
  },

  theme: {
    id: 'theme',
    description: 'Toggle dark mode 10 times on settings and on home.',
    start: 'settings',
    steps: [
      {action: 'repeat', times: 10, steps: [{action: 'tap', target: 'dark-switch', until: {ms: 450}, measure: {frames: true}, name: 'toggle-settings'}]},
      {action: 'goto', target: 'home', until: {ready: 'home'}},
      {action: 'wait', ms: 1500},
      {action: 'repeat', times: 10, steps: [{action: 'tap', target: 'theme-toggle', until: {ms: 450}, measure: {frames: true}, name: 'toggle-home'}]},
    ],
  },

  stress: {
    id: 'stress',
    description: 'Mount and unmount 3,000 views 5 times, then switch calendar months 12 times.',
    start: 'stress-mount',
    steps: [
      {action: 'repeat', times: 5, steps: [
        {action: 'tap', target: 'mount-3000', arm: 'stress-target', until: {ready: 'stress-target'}, measure: {nav: 'stress-target', frames: true, memory: true}, name: 'mount'},
        {action: 'key', key: 'back', until: {ms: 700}, name: 'unmount'},
      ]},
      {action: 'goto', target: 'calendar', until: {ready: 'calendar'}},
      {action: 'repeat', times: 12, steps: [{action: 'tap', target: 'next-month', until: {event: 'month'}, measure: {frames: true}, name: 'month'}]},
    ],
  },

  hiddenheavy: {
    id: 'hiddenheavy',
    description: 'Forty panels of twenty-five views, one visible, swapped sixty times.',
    start: 'hiddenheavy',
    steps: [{action: 'wait', ms: 6000}],
  },

  soak: {
    id: 'soak',
    description: 'All interactive suites back to back for ~10 minutes; memory and frame metrics over time.',
    start: 'home',
    steps: [], // composed in runner.ts from the other suites
  },
};

export const SOAK_ORDER = ['feed', 'chat', 'search', 'shop', 'notes', 'editor', 'reader', 'sheets', 'dashboard', 'theme', 'stress'];

SUITES['commits-textdiff'] = {
  id: 'commits-textdiff',
  description: 'Mounts the View/Text shapes of the W1 differential check and dumps the created host instances.',
  start: 'commits',
  steps: [{action: 'js', controller: 'commits', method: 'textdiff', name: 'textdiff'}],
};

// A repro of a crash in the shared core that does not depend on the JS renderer (both arms): a View
// inside a Text that contains a Text, mounted and unmounted three times, aborts the app about half the time.
SUITES['commits-textdiff-view-in-text'] = {
  id: 'commits-textdiff-view-in-text',
  description: 'Repro: Text > View > Text mounted three times (intermittent native crash on both JS renderers).',
  start: 'commits',
  steps: [1, 2, 3].map(n => ({action: 'js' as const, controller: 'commits', method: 'textdiff', args: [23, 24], name: `view-in-text-${n}`})),
};

// One shape of the differential scenario at a time (`commits-textdiff-<n>`), for diagnosing a mismatch.
for (let n = 0; n < 54; n++) {
  SUITES[`commits-textdiff-${n}`] = {
    id: `commits-textdiff-${n}`,
    description: `Differential shape ${n} alone.`,
    start: 'commits',
    steps: [{action: 'js', controller: 'commits', method: 'textdiff', args: [n, n + 1], name: 'textdiff'}],
  };
}

// Inline views: a commit beside a paragraph must not re-measure that paragraph. The screen's
// `unrelated-toggle` only changes the background of a non-text View, so the commit's profile line
// (`LoomRendererProfile`) should report textMeasure(inPrepare)=0 on both JS renderers.
SUITES['inline-unrelated-commit'] = {
  id: 'inline-unrelated-commit',
  description: 'Inline views steady, then a non-text sibling changes: the commit must measure no text.',
  start: 'inline',
  steps: [
    {action: 'wait', ms: 1500, measure: {frames: true}, name: 'inline-steady'},
    {action: 'tap', target: 'unrelated-toggle', until: {ms: 700}, measure: {frames: true}, name: 'unrelated-commit'},
  ],
};
