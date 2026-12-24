// One of the W3C pointer event examples, full screen, rendered by `<scheme>://probe/pointer/<name>`.
import * as React from 'react';
import {StyleSheet, View} from 'react-native';
import W3CPointerEvents from '../upstream/js/examples/Experimental/W3CPointerEventsExample';

export function PointerExample({name}) {
  const example = W3CPointerEvents.examples.find(item => item.name === name);
  return <View style={styles.screen}>{example != null ? example.render() : null}</View>;
}

const styles = StyleSheet.create({screen: {...StyleSheet.absoluteFillObject, backgroundColor: 'white', paddingTop: 60}});
