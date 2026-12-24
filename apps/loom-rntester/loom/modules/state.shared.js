import * as React from 'react';
import {Button, Text, View} from 'react-native';

export function useRenders() {
  const count = React.useRef(0);
  count.current += 1;
  return count.current;
}

export function Btn({id, title, onPress}) {
  return <Button testID={id} title={title} onPress={onPress} />;
}

export function Out({id, children}) {
  return <Text testID={id}>{children}</Text>;
}

export function show(value) {
  if (typeof value === 'number' && Number.isNaN(value)) return 'NaN';
  if (Object.is(value, -0)) return '-0';
  if (value === undefined) return 'undefined';
  return JSON.stringify(value);
}

export const swatch = {width: 40, height: 20, backgroundColor: '#4a90d9'};

// One example per entry of a table: the id gets the entry's key.
export function each(table, make) {
  return Object.entries(table).map(([key, value]) => make(key, value));
}

export function Frame({id, children}) {
  return (
    <View testID={id} style={{padding: 8}}>
      {children}
    </View>
  );
}
