import * as React from 'react';
import {Button, Pressable, Text, View} from 'react-native';
import {defineChannel, defineProp, defineStyle} from 'react-native-loom';

// Target: 40 examples, written: 43. Definitions are process-wide and a name can be defined once: each case defines its own names the first time it
// renders and shows what the definition did. Stock builds throw "needs the Loom renderer"; each case shows that message instead.

const examples = [];
const add = (name, title, render, platform) => examples.push({name, title: `LOOM: ${title}`, platform, render});
const Btn = ({id, title, onPress}) => <Button testID={id} title={title} onPress={onPress} />;
const T = ({id, children}) => <Text testID={id}>{children}</Text>;
const box = {width: 80, height: 40, backgroundColor: '#ddd'};
const defined = new Map();
// Runs `fn` once per key: the outcome ('ok' or the error) is remembered, since a second definition of a name throws.
const once = (key, fn) => {
  if (!defined.has(key)) {
    try {
      fn();
      defined.set(key, 'ok');
    } catch (e) {
      defined.set(key, `${e.name}: ${String(e.message).slice(0, 80)}`);
    }
  }
  return defined.get(key);
};
const supported = () => {
  try {
    once('probe', () => defineProp('loomRntesterProbe', {expand: () => ({})}));
    return defined.get('probe') === 'ok';
  } catch (e) {
    return false;
  }
};

// A throw from library code while the view is written reaches React as a render error: the boundary reports it.
class Boundary extends React.Component {
  state = {error: null};
  static getDerivedStateFromError(error) {
    return {error};
  }
  render() {
    return this.state.error ? <T id={`${this.props.id}-caught`}>{String(this.state.error.message)}</T> : this.props.children;
  }
}

// A view that takes `props` and reports the outcome of its definition.
function Prop({id, define, props, children, style}) {
  const outcome = once(id, define);
  const [toggle, setToggle] = React.useState(false);
  const live = typeof props === 'function' ? props(toggle) : props;
  return (
    <View testID={`${id}-root`}>
      <Boundary id={id}><View testID={`${id}-target`} style={[box, style]} {...live}>{children}</View></Boundary>
      <T id={`${id}-outcome`}>{outcome}</T>
      <Btn id={`${id}-toggle`} title="Change value" onPress={() => setToggle(t => !t)} />
    </View>
  );
}
const P = (name, title, define, props, style) => add(name, title, () => <Prop id={name} define={define} props={props} style={style} />);

// ---- defineProp ---------------------------------------------------------------------------------------------------
P('prop-expand-style', 'defineProp expand writes style keys', () => defineProp('lrBg', {precedence: 'above', expand: v => ({backgroundColor: v})}), t => ({lrBg: t ? '#d94a4a' : '#4a90d9'}));
P('prop-expand-props', 'defineProp expand writes other props', () => defineProp('lrLabel', {expand: v => ({accessibilityLabel: `label ${v}`})}), t => ({lrLabel: t ? 'two' : 'one'}));
P('prop-expand-null', 'defineProp expand returning null emits nothing', () => defineProp('lrNothing', {expand: () => null}), {lrNothing: 1});
P('prop-expand-reset', 'defineProp expand: keys are reset when the prop stops emitting them', () => defineProp('lrOnly', {expand: v => (v ? {opacity: 0.3} : null)}), t => ({lrOnly: t})); 
P('prop-expand-env', 'defineProp expand reads env', () => defineProp('lrEnv', {precedence: 'above', cache: false, expand: (v, env) => ({backgroundColor: env.colorScheme === 'dark' ? '#222' : '#eee', width: Math.round(env.window.width / 4)})}), {lrEnv: 1});
P('prop-expand-cache', 'defineProp expand result is cached by value', () => { globalThis.__lrCacheCalls = 0; defineProp('lrCached', {expand: v => { globalThis.__lrCacheCalls += 1; return {opacity: v}; }}); }, t => ({lrCached: t ? 0.5 : 1}));
P('prop-precedence-below', "defineProp precedence 'below': the element's own style wins", () => defineProp('lrBelow', {precedence: 'below', expand: () => ({backgroundColor: '#d94a4a'})}), {lrBelow: 1}, {backgroundColor: '#4a90d9'});
P('prop-precedence-above', "defineProp precedence 'above': the library wins", () => defineProp('lrAbove', {precedence: 'above', expand: () => ({backgroundColor: '#d94a4a'})}), {lrAbove: 1}, {backgroundColor: '#4a90d9'});
P('prop-process', 'defineProp process converts the value before it is sent', () => defineProp('lrProcess', {process: v => String(v).toUpperCase()}), t => ({lrProcess: t ? 'b' : 'a'}));
P('prop-diff', 'defineProp diff decides whether an object value changed', () => defineProp('lrDiff', {diff: (a, b) => a.n !== b.n}), t => ({lrDiff: {n: t ? 2 : 1, ignored: Math.random()}}));
P('prop-on-view', 'defineProp on View only', () => defineProp('lrOnView', {on: 'View', expand: () => ({opacity: 0.5})}), {lrOnView: 1});
P('prop-on-list', 'defineProp on several components', () => defineProp('lrOnMany', {on: ['View', 'Text'], expand: () => ({opacity: 0.5})}), {lrOnMany: 1});
P('prop-takes-over', 'defineProp takesOver replaces another library definition', () => { defineProp('lrOwned', {expand: () => ({opacity: 0.2})}); defineProp('lrOwned', {takesOver: true, expand: () => ({opacity: 0.8})}); }, {lrOwned: 1});
P('prop-duplicate-throws', 'defining a name twice throws', () => { defineProp('lrTwice', {}); defineProp('lrTwice', {}); }, {});
P('prop-no-options', 'defineProp with no options', () => defineProp('lrPlain'), {lrPlain: 1});
P('prop-invalid-name', 'defineProp with an invalid name throws', () => defineProp(''), {});
P('prop-invalid-option', 'defineProp with expand that is not a function throws', () => defineProp('lrBadExpand', {expand: 3}), {});
P('prop-expand-throws', 'an expand that throws does not break the render', () => defineProp('lrThrows', {expand: () => { throw new Error('boom'); }}), {lrThrows: 1});
P('prop-expand-throws-update', 'an expand that throws on an update reaches the boundary of its view', () => defineProp('lrThrowsLater', {expand: v => { if (v === 2) throw new Error('boom'); return {opacity: 0.8}; }}), t => ({lrThrowsLater: t ? 2 : 1}));
add('prop-expand-throws-folded-host', 'an expand that throws on a prop a host function maps (a folded Pressable) reaches the boundary', () => {
  const outcome = once('prop-expand-throws-folded-host', () => defineProp('lrThrowsHost', {expand: () => { throw new Error('boom'); }}));
  return (
    <View testID="prop-expand-throws-folded-host-root">
      <Boundary id="prop-expand-throws-folded-host">
        <Pressable testID="prop-expand-throws-folded-host-target" lrThrowsHost={1} style={box}>
          <Text>press</Text>
        </Pressable>
      </Boundary>
      <T id="prop-expand-throws-folded-host-outcome">{outcome}</T>
    </View>
  );
});
P('prop-expand-text', 'defineProp expand on a Text', () => defineProp('lrTextTone', {on: 'Text', expand: v => ({color: v})}), {});
add('prop-text-target', 'a defined prop applies to Text', () => {
  const outcome = once('prop-text-target', () => defineProp('lrTone', {expand: v => ({color: v})}));
  return <View testID="prop-text-target-root"><Text testID="prop-text-target-text" {...{lrTone: '#d94a4a'}}>tinted</Text><T id="prop-text-target-outcome">{outcome}</T></View>;
});
add('prop-image-target', 'a defined prop applies to Image and ScrollView', () => {
  const {Image, ScrollView} = require('react-native');
  const outcome = once('prop-image-target', () => defineProp('lrDim', {expand: v => ({opacity: v})}));
  return (
    <View testID="prop-image-target-root">
      <Image testID="prop-image-target-image" source={{uri: 'data:image/gif;base64,R0lGODlhAQABAIAAAAUEBAAAACwAAAAAAQABAAACAkQBADs='}} style={{width: 30, height: 30}} {...{lrDim: 0.5}} />
      <ScrollView testID="prop-image-target-scroll" style={{height: 40}} {...{lrDim: 0.5}} />
      <T id="prop-image-target-outcome">{outcome}</T>
    </View>
  );
});

// ---- defineStyle ---------------------------------------------------------------------------------------------------
P('style-expand', 'defineStyle expand writes style keys', () => defineStyle('lrSize', {expand: v => ({width: v, height: v})}), t => ({style: {lrSize: t ? 70 : 50}}));
P('style-precedence-above', 'defineStyle precedence above', () => defineStyle('lrTheme', {precedence: 'above', expand: () => ({backgroundColor: '#d94a4a'})}), {style: {width: 80, height: 40, lrTheme: 1, backgroundColor: '#4a90d9'}});
P('style-expand-env', 'defineStyle expand reads env', () => defineStyle('lrDark', {cache: false, expand: (v, env) => ({backgroundColor: env.colorScheme === 'dark' ? '#222' : '#eee'})}), {style: {width: 80, height: 40, lrDark: 1}});
P('style-takes-over', 'defineStyle takesOver', () => { defineStyle('lrStyleOwned', {expand: () => ({opacity: 0.2})}); defineStyle('lrStyleOwned', {takesOver: true, expand: () => ({opacity: 0.8})}); }, {style: {width: 80, height: 40, backgroundColor: '#ddd', lrStyleOwned: 1}});
P('style-duplicate-throws', 'defining a style key twice throws', () => { defineStyle('lrStyleTwice'); defineStyle('lrStyleTwice'); }, {});
P('style-with-transition', 'a defined style key animates with transition', () => defineStyle('lrFade', {expand: v => ({opacity: v})}), t => ({style: {width: 80, height: 40, backgroundColor: '#ddd', lrFade: t ? 0.2 : 1, transition: 400}}));

// ---- defineChannel -------------------------------------------------------------------------------------------------
function ChannelCase({id, name, send}) {
  const [out, setOut] = React.useState('');
  const sender = React.useMemo(() => { const r = {}; try { r.send = defineChannel(name); } catch (e) { r.error = `${e.name}: ${String(e.message).slice(0, 70)}`; } return r; }, [name]);
  return (
    <View testID={`${id}-root`}>
      <Btn id={`${id}-send`} title="Send" onPress={() => { try { sender.send?.(...send); setOut(sender.send ? 'sent' : sender.error); } catch (e) { setOut(`${e.name}: ${String(e.message).slice(0, 70)}`); } }} />
      <T id={`${id}-out`}>{sender.send ? out || 'ready' : sender.error}</T>
    </View>
  );
}
add('channel-send', 'defineChannel returns a sender for tag, numbers and values', () => <ChannelCase id="channel-send" name="loom.rntester.channel" send={[0, [1, 2, 3], ['a', 4, true]]} />);
add('channel-tag-only', 'defineChannel sender with a tag only', () => <ChannelCase id="channel-tag-only" name="loom.rntester.channel.tag" send={[0]} />);
add('channel-bad-args', 'defineChannel sender with invalid arguments', () => <ChannelCase id="channel-bad-args" name="loom.rntester.channel.bad" send={['x', 'y']} />);
add('channel-same-name', 'defineChannel twice with one name returns senders of the same channel', () => <ChannelCase id="channel-same-name" name="loom.rntester.channel" send={[0, [9]]} />);
add('channel-invalid-name', 'defineChannel with an empty name throws', () => <ChannelCase id="channel-invalid-name" name="" send={[0]} />);

// ---- loomHost --------------------------------------------------------------------------------------------------------
const themeStore = {value: 'light', listeners: new Set(), set(v) { this.value = v; this.listeners.forEach(l => l()); }, subscribe(l) { this.listeners.add(l); return () => this.listeners.delete(l); }};
const HostView = props => <View {...props} style={[{backgroundColor: themeStore.value === 'dark' ? '#222' : '#eee'}, props.style]} />;
HostView.loomHost = (props, env) => (props.themed ? {props: {...props, style: [{backgroundColor: themeStore.value === 'dark' ? '#222' : '#eee'}, props.style]}, subscribe: notify => themeStore.subscribe(notify)} : undefined);
HostView.loomHost.mapsProps = true;
function HostCase({id, Wrapper, children}) {
  const [theme, setTheme] = React.useState('light');
  return (
    <View testID={`${id}-root`}>
      <Wrapper testID={`${id}-target`} themed style={{width: 120, height: 40}}>{children}</Wrapper>
      <T id={`${id}-theme`}>{theme}</T>
      <Btn id={`${id}-dark`} title="Dark" onPress={() => { themeStore.set('dark'); setTheme('dark'); }} />
      <Btn id={`${id}-light`} title="Light" onPress={() => { themeStore.set('light'); setTheme('light'); }} />
    </View>
  );
}
add('host-props', 'loomHost maps props and subscribes to a store', () => <HostCase id="host-props" Wrapper={HostView}><HostView themed testID="host-props-child"><Text>folded child</Text></HostView></HostCase>);
const HostRef = props => <View {...props} />;
HostRef.loomHost = (props, env) => ({ref: node => { env.state.mounted = !!node; globalThis.__lrHostRef = (globalThis.__lrHostRef ?? 0) + 1; return () => { globalThis.__lrHostRef -= 1; }; }});
add('host-ref', 'loomHost ref runs after the node exists and cleans up', () => {
  const C = () => {
    const [shown, setShown] = React.useState(true);
    const [n, setN] = React.useState('');
    return (
      <View testID="host-ref-root">
        {shown ? <HostRef testID="host-ref-target" style={box}><Text>ref</Text></HostRef> : null}
        <Btn id="host-ref-read" title="Read refs" onPress={() => setN(String(globalThis.__lrHostRef ?? 0))} />
        <Btn id="host-ref-toggle" title="Unmount" onPress={() => setShown(false)} />
        <T id="host-ref-count">{n}</T>
      </View>
    );
  };
  return <C />;
});
const HostUndefined = props => <View {...props} />;
HostUndefined.loomHost = () => undefined;
add('host-undefined', 'loomHost returning undefined renders as View with the caller ref', () => <View testID="host-undefined-root"><HostUndefined testID="host-undefined-target" style={box} /></View>);
const HostEnv = props => <View {...props} />;
const Ctx = React.createContext('default');
HostEnv.loomHost = (props, env) => ({props: {...props, accessibilityLabel: `ctx ${env.read(Ctx)}`}});
HostEnv.loomHost.mapsProps = true;
add('host-env-read', 'loomHost env.read reads a context at the node', () => (
  <View testID="host-env-root"><Ctx.Provider value="provided"><HostEnv testID="host-env-target" style={box}><Text>env</Text></HostEnv></Ctx.Provider></View>
));
const HostState = props => <View {...props} />;
HostState.loomHost = (props, env) => { env.state.runs = (env.state.runs ?? 0) + 1; return {props: {...props, accessibilityLabel: `runs ${env.state.runs}`}, subscribe: notify => { globalThis.__lrInvalidate = () => env.invalidate(); return () => {}; }}; };
HostState.loomHost.mapsProps = true;
add('host-state-invalidate', 'loomHost env.state and env.invalidate run it again', () => {
  const C = () => <View testID="host-state-root"><HostState testID="host-state-target" style={box}><Text>state</Text></HostState><Btn id="host-state-invalidate" title="Invalidate" onPress={() => globalThis.__lrInvalidate?.()} /></View>;
  return <C />;
});
add('host-unfolded-same', 'a wrapper with loomHost looks the same folded and unfolded', () => <HostCase id="host-unfolded-same" Wrapper={HostView}><Text>same</Text></HostCase>);
add('host-text', 'loomHost on a Text wrapper', () => {
  const HostText = props => <Text {...props} />;
  HostText.loomHost = props => ({props: {...props, style: [{color: '#d94a4a'}, props.style]}});
  HostText.loomHost.mapsProps = true;
  return <View testID="host-text-root"><HostText testID="host-text-target">wrapped text</HostText></View>;
});

// ---- contracts a library relies on ------------------------------------------------------------------------------------
add('contract-measure-callback', 'a library measures a view with ref.measure', () => {
  const C = () => {
    const ref = React.useRef(null);
    const [out, setOut] = React.useState('');
    return (
      <View testID="contract-measure-root">
        <View ref={ref} testID="contract-measure-target" style={{...box, width: 77, height: 33}} />
        <Btn id="contract-measure-run" title="measure" onPress={() => ref.current?.measure((x, y, w, h) => setOut(`${Math.round(w)}x${Math.round(h)}`))} />
        <Btn id="contract-measure-window" title="measureInWindow" onPress={() => ref.current?.measureInWindow((x, y, w, h) => setOut(`${Math.round(w)}x${Math.round(h)} w`))} />
        <T id="contract-measure-out">{out}</T>
      </View>
    );
  };
  return <C />;
});
add('contract-set-native-props', 'a library writes props with setNativeProps', () => {
  const C = () => {
    const ref = React.useRef(null);
    return (
      <View testID="contract-native-props-root">
        <View ref={ref} testID="contract-native-props-target" style={box} />
        <Btn id="contract-native-props-run" title="Set" onPress={() => ref.current?.setNativeProps({style: {backgroundColor: '#d94a4a', width: 120}})} />
      </View>
    );
  };
  return <C />;
});
add('contract-find-node', 'a library finds a node handle for a ref', () => {
  const C = () => {
    const ref = React.useRef(null);
    const [out, setOut] = React.useState('');
    return (
      <View testID="contract-find-root">
        <View ref={ref} testID="contract-find-target" style={box} />
        <Btn id="contract-find-run" title="Find" onPress={() => setOut(`${typeof ref.current?.__nativeTag === 'number' || ref.current?._nativeTag != null || ref.current != null}`)} />
        <T id="contract-find-out">{out}</T>
      </View>
    );
  };
  return <C />;
});
add('contract-supported', 'definitions need the Loom renderer', () => <View testID="contract-supported-root"><T id="contract-supported-out">{String(supported())}</T></View>);

export default {
  moduleKey: 'LoomLibraries',
  title: 'LOOM Libraries',
  description: 'defineProp, defineStyle, defineChannel and loomHost, plus the view contracts libraries rely on.',
  category: 'Loom',
  examples,
};
