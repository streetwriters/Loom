// A flex child's border changes in a second commit; its parent's height afterwards (131 for a fresh layout of the final
// tree) shows whether the child's flex basis was refreshed. Rendered over the app by `<scheme>://probe/flex-basis`.
import * as React from 'react';
import {Platform, View} from 'react-native';

export function FlexBasisRepro({onResult}) {
  const [border, setBorder] = React.useState(4);
  const heights = React.useRef([]);
  const onLayout = event => {
    heights.current.push(event.nativeEvent.layout.height);
  };
  React.useEffect(() => {
    const first = setTimeout(() => setBorder(2), 400);
    const second = setTimeout(() => onResult({label: 'flex-basis', platform: Platform.OS, borderWidthOnA: border, parentHeights: heights.current}), 900);
    return () => {
      clearTimeout(first);
      clearTimeout(second);
    };
  }, []);
  return (
    <View style={{position: 'absolute', top: 100, left: 0, width: 300, backgroundColor: 'white'}} pointerEvents="none">
      <View onLayout={onLayout} testID="flex-basis-parent" style={{width: 77, borderWidth: 4, flexDirection: 'column-reverse'}}>
        <View testID="flex-basis-a" style={{flex: 1, marginTop: 13, flexDirection: 'row', borderWidth: border}} />
        <View style={{height: 100, margin: 3}} />
      </View>
    </View>
  );
}
