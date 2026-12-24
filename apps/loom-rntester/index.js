// The probe hook is installed before React Native loads. Registers RNTesterApp from the synced upstream sources.
import './probe/hook';
import * as React from 'react';
import {AppRegistry, Platform, View} from 'react-native';
import {emit, installProbe} from './probe/probe';
import {FlexBasisRepro} from './probe/flexBasisRepro';
import {TouchableCases} from './probe/touchableCases';
import {PointerExample} from './probe/pointerExample';
import {ObserverCases} from './probe/observerCases';
import UpstreamApp from './upstream/js/RNTesterApp';

// `<scheme>://probe/flex-basis` shows the repro over the app, in either flavor.
const App = UpstreamApp;
AppRegistry.registerComponent('RNTesterApp', () => function ProbedApp(props) {
  const [shown, setShown] = React.useState(false);
  const [touchable, setTouchable] = React.useState(false);
  const [pointerExample, setPointerExample] = React.useState(null);
  const [observers, setObservers] = React.useState(false);
  React.useEffect(() => {
    globalThis.__showFlexBasisRepro = () => setShown(true);
    globalThis.__showTouchableCases = () => setTouchable(true);
    globalThis.__showPointerExample = name => setPointerExample(name);
    globalThis.__showObserverCases = () => setObservers(true);
    emit({label: 'ready', platform: Platform.OS});
  }, []);
  return (
    <View style={{flex: 1}}>
      <App {...props} />
      {shown ? <FlexBasisRepro onResult={emit} /> : null}
      {touchable ? <TouchableCases /> : null}
      {pointerExample != null ? <PointerExample key={pointerExample} name={pointerExample} /> : null}
      {observers ? <ObserverCases onResult={emit} /> : null}
    </View>
  );
});

installProbe();
