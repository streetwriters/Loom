// The pass rule of every example, read by the runner and the gate (never bundled into the app).
//   parity:   the feature has a React Native equivalent. `twin` is 'stock' (the stock flavor renders the same example),
//             'inline' (the example renders the plain version itself and the flow compares them), a twin example's name
//             written with a leading '+' for a suffix ('+-flatlist') or the full name.
//   baseline: purely new: a recorded Loom baseline and the flow's assertions.
//   fallback: checked on the stock flavor for every example: it renders without errors or warnings.
// The first entry of a module whose pattern matches an example name wins; an example no entry matches fails the gate.
const stock = {rule: 'parity', twin: 'stock'};
const base = {rule: 'baseline'};
const suffix = value => ({rule: 'parity', twin: `+${value}`});

module.exports = {
  LoomRenderer: [[/^(renderer-info|which-renderer-runs|keep-fast-|signal-vs-state)/, base], [/./, stock]],
  LoomFolding: [[/./, stock]],
  LoomState: [[/./, {rule: 'parity', twin: 'inline'}]],
  LoomLists: [
    [/-flatlist$/, {rule: 'baseline', role: 'twin'}],
    [/^(data-basic|data-empty|data-single|data-varied-heights|sections-basic|header-footer-empty|columns-[1235]|inverted|horizontal|sticky-indices|end-reached|viewable|viewable-percent|viewable-area|viewable-min-time|extra-data|flatlist-scroll-props|flatlist-separator)$/, suffix('-flatlist')],
    [/./, base],
  ],
  LoomMotion: [
    [/^transition-(opacity|backgroundColor|transform)$/, suffix('-twin')],
    [/^(animated-|layout-animation-|reanimated-)/, stock],
    [/-twin$/, {rule: 'baseline', role: 'twin'}],
    [/./, base],
  ],
  LoomPaint: [[/./, base]],
  LoomLayout: [
    [/^when-(max-width|min-width|range)$/, suffix('-twin')],
    [/^measure-(single|wrap)$/, suffix('-twin')],
    [/^input-signal$/, suffix('-twin')],
    [/-twin$/, {rule: 'baseline', role: 'twin'}],
    [/^(text-|nested-text|use-layout-position)/, stock],
    [/./, base],
  ],
  LoomStartup: [[/./, base]],
  LoomSettingsModule: [[/./, base]],
  LoomLibraries: [[/^contract-/, stock], [/./, base]],
  LoomTools: [[/./, base]],
  LoomRegressions: [[/^(nested-|line-spacing-|extras-)/, base], [/./, stock]],
};
