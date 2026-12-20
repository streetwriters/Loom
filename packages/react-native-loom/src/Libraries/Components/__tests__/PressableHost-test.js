'use strict';

jest.mock('../../Pressability/PressabilityDebug', () => ({PressabilityDebugView: () => null}));
jest.mock('../../Pressability/usePressability', () => ({__esModule: true, default: () => ({})}));
jest.mock('../../Utilities/useMergeRefs', () => ({__esModule: true, default: () => null}));
jest.mock('../View/View', () => ({__esModule: true, default: 'View', loomHostViewProps: () => null}));
jest.mock('../../StyleSheet/flattenStyle', () => ({__esModule: true, default: style => style}));
jest.mock('../Pressable/useAndroidRippleForView', () => ({__esModule: true, default: () => ({})}), {virtual: true});
jest.mock('react-native/Libraries/Components/Pressable/useAndroidRippleForView', () => ({__esModule: true, default: () => ({})}));
jest.mock('../../Renderer/loom/LoomSelect', () => ({}));
jest.mock('../../Renderer/loom/LoomSignals', () => ({}));
jest.mock('../../Pressability/Pressability', () => {
  return class Pressability {
    configure() {}
    reset() {}
    getEventHandlers() {
      return {};
    }
  };
});

const {loomHost} = require('../Pressable/Pressable');

test('a press that outlives a theme change draws the new theme', () => {
  const env = {state: {}, invalidate: jest.fn()};
  const style = dark => ({pressed}) => ({
    backgroundColor: dark ? (pressed ? 'blue' : 'black') : pressed ? 'red' : 'green',
  });
  const first = loomHost({style: style(false), onPress() {}}, env);
  expect(first.props.style.backgroundColor).toBe('green');
  env.state.onPressIn({});
  expect(env.invalidate).toHaveBeenCalledTimes(1);
  expect(loomHost({style: style(false)}, env).props.style.backgroundColor).toBe('red');
  // React commits the theme change while the press is still held.
  expect(loomHost({style: style(true)}, env).props.style.backgroundColor).toBe('blue');
  env.state.onPressOut({});
  expect(loomHost({style: style(true)}, env).props.style.backgroundColor).toBe('black');
});
