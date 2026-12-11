/**
 * The in-app performance reporter (`LoomPerformance.enableReporter()`), rendered by AppContainer like LogBox's bar.
 * Once the app is ready a bar shows the time to interactive and the long frames so far. It cannot be dismissed, only
 * moved (drag) or shrunk to a small floating button, so it can always be reopened in a release build. Tapping either
 * opens the full report; closing the report starts a new session.
 */
'use strict';

const React = require('react');
const {Modal, PanResponder, Pressable, ScrollView, Share, StyleSheet, Text, View, useWindowDimensions} = require('react-native');
const {LoomPerformance} = require('./LoomPerformance');

const TAP_SLOP = 6;
const PHASE_COLORS = {
  javascript: '#F7B32B',
  commit: '#61DAFB',
  mount: '#2EC4B6',
  replay: '#B084F5',
  other: '#8A94A6',
};
const SEVERITY_COLORS = {high: '#FF5C5C', medium: '#F7B32B', low: '#8A94A6'};

// Where the bar sits and whether it is shrunk: kept across re-renders and report views for the process.
const placement = {x: 12, y: -1, collapsed: false};

function ttiColor(tti) {
  if (tti == null) {
    return '#8A94A6';
  }
  return tti < 1000 ? '#3DDC84' : tti < 2000 ? '#F7B32B' : '#FF5C5C';
}

function ms(value) {
  return value == null ? '–' : value >= 1000 ? `${(value / 1000).toFixed(2)} s` : `${Math.round(value)} ms`;
}

function useLive() {
  const [, setVersion] = React.useState(0);
  React.useEffect(() => {
    const off = LoomPerformance._subscribe(() => setVersion(v => v + 1));
    // Long frames are taken from the native monitor once a second.
    const timer = setInterval(() => LoomPerformance._sessionFrames(), 1000);
    return () => {
      off();
      clearInterval(timer);
    };
  }, []);
}

/** The first frame the app drew with the reporter mounted: TTI when the app never calls `markReady()`. */
function useFirstFrameMark() {
  const [ready, setReady] = React.useState(false);
  React.useEffect(() => {
    let second = 0;
    const first = requestAnimationFrame(() => {
      second = requestAnimationFrame(() => {
        const ui = global.nativeFabricUIManager;
        if (ui != null && typeof ui.loomLaunchMark === 'function') {
          ui.loomLaunchMark('reporter_first_frame');
        }
        setReady(true);
      });
    });
    return () => {
      cancelAnimationFrame(first);
      cancelAnimationFrame(second);
    };
  }, []);
  return ready;
}

function Floating({onOpen}) {
  const window = useWindowDimensions();
  const [position, setPosition] = React.useState(() => ({
    x: placement.x,
    y: placement.y >= 0 ? placement.y : Math.max(60, window.height - 160),
  }));
  const [collapsed, setCollapsed] = React.useState(placement.collapsed);
  const start = React.useRef(position);
  const latest = React.useRef(position);
  latest.current = position;
  const responder = React.useMemo(
    () =>
      PanResponder.create({
        onStartShouldSetPanResponder: () => false,
        onMoveShouldSetPanResponder: (_, g) => Math.abs(g.dx) > TAP_SLOP || Math.abs(g.dy) > TAP_SLOP,
        onPanResponderGrant: () => {
          start.current = latest.current;
        },
        onPanResponderMove: (_, g) => {
          const next = {
            x: Math.min(Math.max(0, start.current.x + g.dx), window.width - 48),
            y: Math.min(Math.max(20, start.current.y + g.dy), window.height - 60),
          };
          placement.x = next.x;
          placement.y = next.y;
          setPosition(next);
        },
      }),
    [window.width, window.height],
  );
  const {tti} = LoomPerformance._launchWaterfall();
  const frames = LoomPerformance._sessionFrames(true).length;
  const color = ttiColor(tti);

  if (collapsed) {
    return (
      <View {...responder.panHandlers} style={[styles.floating, {left: position.x, top: position.y}]}>
        <Pressable
          accessibilityRole="button"
          accessibilityLabel="Open the performance report"
          onPress={onOpen}
          style={styles.dot}>
          <View style={[styles.dotRing, {borderColor: color}]}>
            <Text style={styles.dotText}>{tti == null ? '…' : Math.round(tti / 100) / 10}</Text>
          </View>
          {frames > 0 ? <View style={styles.badge} /> : null}
        </Pressable>
      </View>
    );
  }
  return (
    <View {...responder.panHandlers} style={[styles.floating, {left: position.x, top: position.y}]}>
      <Pressable
        accessibilityRole="button"
        accessibilityLabel="Open the performance report"
        onPress={onOpen}
        style={styles.bar}>
        <View style={[styles.light, {backgroundColor: color}]} />
        <Text style={styles.barLabel}>TTI</Text>
        <Text style={styles.barValue}>{ms(tti)}</Text>
        <View style={styles.barDivider} />
        <Text style={[styles.barValue, frames > 0 && {color: '#F7B32B'}]}>{frames}</Text>
        <Text style={styles.barLabel}>{frames === 1 ? 'long frame' : 'long frames'}</Text>
        <Pressable
          accessibilityRole="button"
          accessibilityLabel="Shrink to a button"
          hitSlop={10}
          onPress={() => {
            placement.collapsed = true;
            setCollapsed(true);
          }}
          style={styles.shrink}>
          <Text style={styles.shrinkText}>–</Text>
        </Pressable>
      </Pressable>
    </View>
  );
}

function Section({title, note, children}) {
  return (
    <View style={styles.section}>
      <View style={styles.sectionHead}>
        <Text style={styles.sectionTitle}>{title}</Text>
        {note != null ? <Text style={styles.sectionNote}>{note}</Text> : null}
      </View>
      {children}
    </View>
  );
}

function Waterfall({launch}) {
  const end = Math.max(launch.tti || 0, ...launch.marks.map(m => m.at), 1);
  return (
    <View>
      <View style={styles.ttiRow}>
        <Text style={[styles.ttiValue, {color: ttiColor(launch.tti)}]}>{ms(launch.tti)}</Text>
        <Text style={styles.ttiLabel}>time to interactive, from process start</Text>
      </View>
      {launch.marks.map(m => (
        <View key={m.name} style={styles.waterRow}>
          <Text style={styles.waterName} numberOfLines={1}>
            {m.name.replace(/_/g, ' ')}
          </Text>
          <View style={styles.waterTrack}>
            <View
              style={[
                styles.waterBar,
                {
                  left: `${((m.at - m.gap) / end) * 100}%`,
                  width: `${Math.max(1, (m.gap / end) * 100)}%`,
                },
              ]}
            />
          </View>
          <Text style={styles.waterMs}>{Math.round(m.at)}</Text>
        </View>
      ))}
      {launch.marks.length === 0 ? <Text style={styles.empty}>No launch marks on this platform.</Text> : null}
    </View>
  );
}

function Bars({rows, unit}) {
  const max = Math.max(...rows.map(r => r.ms), 1);
  return rows.map((r, i) => (
    <View key={`${r.name}${i}`} style={styles.hotRow}>
      <View style={styles.hotText}>
        <Text style={styles.hotName} numberOfLines={1}>
          {r.name}
        </Text>
        {r.source ? (
          <Text style={styles.hotSource} numberOfLines={1}>
            {r.source}
          </Text>
        ) : null}
        <View style={styles.hotTrack}>
          <View style={[styles.hotBar, {width: `${(r.ms / max) * 100}%`}]} />
        </View>
      </View>
      <Text style={styles.hotMs}>
        {Math.round(r.ms)} ms
        {unit && r.share != null ? `\n${Math.round(r.share * 100)}%` : ''}
      </Text>
    </View>
  ));
}

function PhaseBar({byPhase}) {
  const total = Object.values(byPhase).reduce((a, b) => a + b, 0) || 1;
  return (
    <View>
      <View style={styles.phaseTrack}>
        {Object.keys(byPhase).map(phase =>
          byPhase[phase] > 0 ? (
            <View
              key={phase}
              style={{
                flex: byPhase[phase] / total,
                backgroundColor: PHASE_COLORS[phase],
              }}
            />
          ) : null,
        )}
      </View>
      <View style={styles.legend}>
        {Object.keys(byPhase).map(phase => (
          <View key={phase} style={styles.legendItem}>
            <View style={[styles.legendDot, {backgroundColor: PHASE_COLORS[phase]}]} />
            <Text style={styles.legendText}>
              {phase} {Math.round(byPhase[phase])} ms
            </Text>
          </View>
        ))}
      </View>
    </View>
  );
}

const TABS = [
  {key: 'targets', label: 'Targets'},
  {key: 'launch', label: 'Launch'},
  {key: 'jank', label: 'Jank'},
  {key: 'profiler', label: 'Profiler'},
];

function Report({report, onClose}) {
  const [tab, setTab] = React.useState('targets');
  const share = () => {
    if (report.cpuProfile != null) {
      Share.share({
        title: 'loom.cpuprofile',
        message: report.cpuProfile,
      }).catch(() => {});
    }
  };
  return (
    <Modal visible transparent animationType="slide" statusBarTranslucent onRequestClose={onClose}>
      <View style={styles.scrim}>
        <View style={styles.sheet}>
          <View style={styles.header}>
            <View>
              <View style={styles.titleRow}>
                <View style={styles.logo}>
                  <View style={[styles.orbit, {transform: [{rotate: '0deg'}]}]} />
                  <View style={[styles.orbit, {transform: [{rotate: '60deg'}]}]} />
                  <View style={[styles.orbit, {transform: [{rotate: '-60deg'}]}]} />
                  <View style={styles.nucleus} />
                </View>
                <Text style={styles.title}>Performance</Text>
              </View>
              <Text style={styles.subtitle}>Session of {ms(report.durationMs)} · release-safe profile</Text>
            </View>
            <Pressable accessibilityRole="button" onPress={onClose} hitSlop={10} style={styles.done}>
              <Text style={styles.doneText}>Done</Text>
            </Pressable>
          </View>
          <View style={styles.tabs}>
            {TABS.map(t => (
              <Pressable
                key={t.key}
                accessibilityRole="tab"
                accessibilityState={{selected: tab === t.key}}
                onPress={() => setTab(t.key)}
                style={[styles.tab, tab === t.key && styles.tabOn]}>
                <Text style={[styles.tabText, tab === t.key && styles.tabTextOn]}>{t.label}</Text>
              </Pressable>
            ))}
          </View>
          <ScrollView contentContainerStyle={styles.body}>
            {tab === 'targets' ? (
              <>
                <Section title="Optimization targets" note="ranked by time">
                  {report.targets.length === 0 ? (
                    <Text style={styles.empty}>Nothing stands out in this session.</Text>
                  ) : null}
                  {report.targets.map((t, i) => (
                    <View key={i} style={styles.target}>
                      <View style={[styles.targetEdge, {backgroundColor: SEVERITY_COLORS[t.severity]}]} />
                      <View style={styles.targetBody}>
                        <Text style={styles.targetTitle}>{t.title}</Text>
                        <Text style={styles.targetDetail}>{t.detail}</Text>
                      </View>
                    </View>
                  ))}
                </Section>
              </>
            ) : null}
            {tab === 'launch' ? (
              <>
                <Section title="Launch">
                  <Waterfall launch={report.launch} />
                </Section>
                {report.fold != null ? (
                  <Section title="Folding" note={`${report.fold.trees} compiled trees`}>
                    <Text style={styles.caption}>
                      {`${report.fold.folded} renders folded · ${report.fold.unfolded} unfolded`}
                    </Text>
                    {report.fold.unfolded > 0 ? (
                      <Text style={styles.caption}>
                        {`unfolded: ${report.fold.unfoldedByReason.component} other component · ${report.fold.unfoldedByReason.folding} folding off · ${report.fold.unfoldedByReason.text} text`}
                      </Text>
                    ) : null}
                  </Section>
                ) : null}
              </>
            ) : null}
            {tab === 'jank' ? (
              <>
                <Section
                  title="Long frames"
                  note={
                    report.frames.count > 0 ? `${report.frames.count}, worst ${ms(report.frames.worstMs)}` : undefined
                  }>
                  {report.frames.count === 0 ? (
                    <Text style={styles.empty}>No frame went over budget.</Text>
                  ) : (
                    <>
                      <PhaseBar byPhase={report.frames.byPhase} />
                      {report.frames.list
                        .slice()
                        .sort((a, b) => b.duration - a.duration)
                        .slice(0, 8)
                        .map((f, i) => (
                          <View key={i} style={styles.frameRow}>
                            <Text style={styles.frameAt}>at {ms(f.at)}</Text>
                            <View style={styles.frameTrack}>
                              {Object.keys(PHASE_COLORS).map(phase =>
                                f.phases && f.phases[phase] > 0 ? (
                                  <View
                                    key={phase}
                                    style={{
                                      flex: f.phases[phase],
                                      backgroundColor: PHASE_COLORS[phase],
                                    }}
                                  />
                                ) : null,
                              )}
                            </View>
                            <Text style={styles.frameMs}>{Math.round(f.duration)} ms</Text>
                          </View>
                        ))}
                    </>
                  )}
                </Section>
                <Section
                  title="Commits"
                  note={`${report.commits.count}, ${ms(report.commits.totalMs)} total, worst ${ms(report.commits.worstMs)}`}>
                  {report.commits.slow.length === 0 ? (
                    <Text style={styles.empty}>No commit took longer than a frame.</Text>
                  ) : (
                    <Bars
                      rows={report.commits.slow.slice(0, 8).map(c => ({
                        name: `at ${ms(c.at)}`,
                        ms: c.duration,
                      }))}
                    />
                  )}
                </Section>
              </>
            ) : null}
            {tab === 'profiler' ? (
              <>
                <Section
                  title="JavaScript"
                  note={report.js != null ? `${ms(report.js.busyMs)} busy of ${ms(report.js.sampledMs)}` : undefined}>
                  {report.js == null ? (
                    <Text style={styles.empty}>
                      No samples: the Hermes sampling profiler is not available in this build.
                    </Text>
                  ) : (
                    <>
                      <Text style={styles.caption}>Self time: where JavaScript was running</Text>
                      <Bars rows={report.js.self.slice(0, 10)} unit />
                      <Text style={[styles.caption, {marginTop: 14}]}>Total time: including what they called</Text>
                      <Bars rows={report.js.total.slice(0, 8)} unit />
                    </>
                  )}
                </Section>
                {report.cpuProfile != null ? (
                  <Pressable accessibilityRole="button" onPress={share} style={styles.shareButton}>
                    <Text style={styles.shareText}>Share the JavaScript profile (.cpuprofile)</Text>
                    <Text style={styles.shareNote}>Opens in Chrome DevTools: Performance, Load profile</Text>
                  </Pressable>
                ) : null}
              </>
            ) : null}
          </ScrollView>
        </View>
      </View>
    </Modal>
  );
}

function LoomReporter() {
  useLive();
  const firstFrame = useFirstFrameMark();
  const [report, setReport] = React.useState(null);
  if (!firstFrame) {
    return null;
  }
  return (
    <>
      <Floating onOpen={() => setReport(LoomPerformance.report())} />
      {report !== null ? (
        <Report
          report={report}
          onClose={() => {
            setReport(null);
            LoomPerformance.startProfiling();
          }}
        />
      ) : null}
    </>
  );
}

const styles = StyleSheet.create({
  floating: {position: 'absolute', zIndex: 10000, elevation: 30},
  bar: {
    flexDirection: 'row',
    alignItems: 'center',
    paddingLeft: 12,
    paddingRight: 6,
    height: 38,
    borderRadius: 19,
    backgroundColor: 'rgba(32, 35, 42, 0.96)',
    borderWidth: StyleSheet.hairlineWidth,
    borderColor: 'rgba(255, 255, 255, 0.14)',
    shadowColor: '#000',
    shadowOpacity: 0.3,
    shadowRadius: 10,
    shadowOffset: {width: 0, height: 4},
  },
  light: {width: 8, height: 8, borderRadius: 4, marginRight: 8},
  barLabel: {
    color: '#8A94A6',
    fontSize: 12,
    fontWeight: '500',
    marginHorizontal: 4,
  },
  barValue: {
    color: '#F2F4F8',
    fontSize: 13,
    fontWeight: '700',
    fontVariant: ['tabular-nums'],
  },
  barDivider: {
    width: StyleSheet.hairlineWidth,
    height: 16,
    backgroundColor: 'rgba(255,255,255,0.2)',
    marginHorizontal: 8,
  },
  shrink: {
    marginLeft: 6,
    width: 26,
    height: 26,
    borderRadius: 13,
    alignItems: 'center',
    justifyContent: 'center',
    backgroundColor: 'rgba(255,255,255,0.08)',
  },
  shrinkText: {
    color: '#C9D1DD',
    fontSize: 16,
    fontWeight: '700',
    marginTop: -2,
  },
  dot: {
    width: 44,
    height: 44,
    borderRadius: 22,
    alignItems: 'center',
    justifyContent: 'center',
    backgroundColor: 'rgba(32, 35, 42, 0.96)',
    shadowColor: '#000',
    shadowOpacity: 0.3,
    shadowRadius: 8,
    shadowOffset: {width: 0, height: 3},
  },
  dotRing: {
    width: 34,
    height: 34,
    borderRadius: 17,
    borderWidth: 2,
    alignItems: 'center',
    justifyContent: 'center',
  },
  dotText: {
    color: '#F2F4F8',
    fontSize: 11,
    fontWeight: '700',
    fontVariant: ['tabular-nums'],
  },
  badge: {
    position: 'absolute',
    top: 4,
    right: 4,
    width: 9,
    height: 9,
    borderRadius: 5,
    backgroundColor: '#F7B32B',
  },
  scrim: {
    position: 'absolute',
    top: 0,
    right: 0,
    bottom: 0,
    left: 0,
    zIndex: 2147483647,
    elevation: 40,
    backgroundColor: 'rgba(0,0,0,0.45)',
  },
  sheet: {
    flex: 1,
    marginTop: 54,
    backgroundColor: '#20232A',
    borderTopLeftRadius: 18,
    borderTopRightRadius: 18,
    overflow: 'hidden',
  },
  header: {
    flexDirection: 'row',
    alignItems: 'center',
    justifyContent: 'space-between',
    paddingHorizontal: 18,
    paddingTop: 18,
    paddingBottom: 12,
    borderBottomWidth: StyleSheet.hairlineWidth,
    borderBottomColor: 'rgba(255,255,255,0.1)',
  },
  title: {color: '#F2F4F8', fontSize: 20, fontWeight: '700'},
  titleRow: {flexDirection: 'row', alignItems: 'center'},
  logo: {width: 26, height: 26, marginRight: 9, alignItems: 'center', justifyContent: 'center'},
  orbit: {position: 'absolute', width: 26, height: 10, borderRadius: 13, borderWidth: 1.5, borderColor: '#61DAFB'},
  nucleus: {width: 5, height: 5, borderRadius: 2.5, backgroundColor: '#61DAFB'},
  subtitle: {color: '#8A94A6', fontSize: 12, marginTop: 2},
  done: {
    paddingHorizontal: 14,
    paddingVertical: 7,
    borderRadius: 14,
    backgroundColor: 'rgba(97,218,251,0.16)',
  },
  doneText: {color: '#61DAFB', fontSize: 14, fontWeight: '600'},
  body: {padding: 16, paddingBottom: 48},
  tabs: {
    flexDirection: 'row',
    marginHorizontal: 16,
    marginTop: 12,
    padding: 3,
    borderRadius: 11,
    backgroundColor: '#282C34',
  },
  tab: {flex: 1, paddingVertical: 7, borderRadius: 8, alignItems: 'center'},
  tabOn: {backgroundColor: '#3A404C'},
  tabText: {color: '#8A94A6', fontSize: 13, fontWeight: '600'},
  tabTextOn: {color: '#F2F4F8'},
  section: {
    marginBottom: 16,
    padding: 14,
    borderRadius: 14,
    backgroundColor: '#282C34',
    borderWidth: StyleSheet.hairlineWidth,
    borderColor: 'rgba(255,255,255,0.06)',
  },
  sectionHead: {
    flexDirection: 'row',
    justifyContent: 'space-between',
    alignItems: 'baseline',
    marginBottom: 10,
  },
  sectionTitle: {color: '#F2F4F8', fontSize: 15, fontWeight: '700'},
  sectionNote: {
    color: '#8A94A6',
    fontSize: 12,
    fontVariant: ['tabular-nums'],
  },
  caption: {
    color: '#8A94A6',
    fontSize: 11,
    fontWeight: '600',
    marginBottom: 6,
    textTransform: 'uppercase',
  },
  empty: {color: '#8A94A6', fontSize: 13},
  target: {
    flexDirection: 'row',
    marginBottom: 10,
    borderRadius: 10,
    backgroundColor: '#30353F',
    overflow: 'hidden',
  },
  targetEdge: {width: 4},
  targetBody: {flex: 1, padding: 10},
  targetTitle: {color: '#F2F4F8', fontSize: 13, fontWeight: '600'},
  targetDetail: {
    color: '#A9B2C3',
    fontSize: 12,
    marginTop: 3,
    lineHeight: 17,
  },
  ttiRow: {flexDirection: 'row', alignItems: 'baseline', marginBottom: 12},
  ttiValue: {
    fontSize: 30,
    fontWeight: '800',
    fontVariant: ['tabular-nums'],
    marginRight: 8,
  },
  ttiLabel: {color: '#8A94A6', fontSize: 12, flex: 1},
  waterRow: {flexDirection: 'row', alignItems: 'center', height: 22},
  waterName: {color: '#C9D1DD', fontSize: 11, width: 118},
  waterTrack: {
    flex: 1,
    height: 8,
    borderRadius: 4,
    backgroundColor: 'rgba(255,255,255,0.05)',
    marginHorizontal: 8,
  },
  waterBar: {
    position: 'absolute',
    top: 0,
    bottom: 0,
    borderRadius: 4,
    backgroundColor: '#61DAFB',
  },
  waterMs: {
    color: '#8A94A6',
    fontSize: 11,
    width: 44,
    textAlign: 'right',
    fontVariant: ['tabular-nums'],
  },
  hotRow: {flexDirection: 'row', alignItems: 'center', marginBottom: 9},
  hotText: {flex: 1},
  hotName: {color: '#F2F4F8', fontSize: 12, fontWeight: '600'},
  hotSource: {color: '#6F7A8E', fontSize: 10, marginTop: 1},
  hotTrack: {
    height: 5,
    borderRadius: 3,
    backgroundColor: 'rgba(255,255,255,0.05)',
    marginTop: 4,
  },
  hotBar: {height: 5, borderRadius: 3, backgroundColor: '#F7B32B'},
  hotMs: {
    color: '#C9D1DD',
    fontSize: 11,
    width: 58,
    textAlign: 'right',
    fontVariant: ['tabular-nums'],
  },
  phaseTrack: {
    flexDirection: 'row',
    height: 12,
    borderRadius: 6,
    overflow: 'hidden',
    backgroundColor: '#30353F',
  },
  legend: {
    flexDirection: 'row',
    flexWrap: 'wrap',
    marginTop: 8,
    marginBottom: 6,
  },
  legendItem: {
    flexDirection: 'row',
    alignItems: 'center',
    marginRight: 12,
    marginBottom: 4,
  },
  legendDot: {width: 8, height: 8, borderRadius: 4, marginRight: 5},
  legendText: {color: '#A9B2C3', fontSize: 11},
  frameRow: {flexDirection: 'row', alignItems: 'center', height: 22},
  frameAt: {
    color: '#8A94A6',
    fontSize: 11,
    width: 70,
    fontVariant: ['tabular-nums'],
  },
  frameTrack: {
    flex: 1,
    flexDirection: 'row',
    height: 8,
    borderRadius: 4,
    overflow: 'hidden',
    marginHorizontal: 8,
  },
  frameMs: {
    color: '#C9D1DD',
    fontSize: 11,
    width: 52,
    textAlign: 'right',
    fontVariant: ['tabular-nums'],
  },
  shareButton: {
    padding: 14,
    borderRadius: 14,
    backgroundColor: 'rgba(97,218,251,0.12)',
    alignItems: 'center',
  },
  shareText: {color: '#61DAFB', fontSize: 14, fontWeight: '600'},
  shareNote: {color: '#6F7A8E', fontSize: 11, marginTop: 3},
});

module.exports = {default: LoomReporter};
