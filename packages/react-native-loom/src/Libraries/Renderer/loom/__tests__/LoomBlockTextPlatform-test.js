/** The props of a folded Text are the ones TextImpl gives the native text, on every platform. */
'use strict';

global.__DEV__ = false;
global.__fbBatchedBridgeConfig = {remoteModuleConfig: [], localModulesConfig: []};

const text = os => {
  jest.resetModules();
  jest.doMock('../../../Utilities/Platform', () => ({__esModule: true, default: {OS: os, select: spec => spec[os] ?? spec.default}}));
  jest.doMock('../../../Pressability/PressabilityDebug', () => ({}));
  jest.doMock('../../../Pressability/usePressability', () => ({__esModule: true, default: () => null}));
  jest.doMock('../../../StyleSheet/processColor', () => ({__esModule: true, default: color => color}));
  jest.doMock('../../../StyleSheet/StyleSheet', () => ({__esModule: true, default: {create: styles => styles}}));
  jest.doMock('../../../Text/TextNativeComponent', () => ({NativeText: 'RCTText', NativeVirtualText: 'RCTVirtualText', NativeSelectableText: 'RCTSelectableText'}));
  return require('../../../Text/Text');
};

test.each([
  ['ios', true],
  ['android', false],
  ['macos', undefined],
])('a folded Text on %s', (os, accessible) => {
  const {loomBlockTextProps} = text(os);
  expect(loomBlockTextProps({})).toMatchObject({allowFontScaling: true, ellipsizeMode: 'tail'});
  expect(loomBlockTextProps({}).accessible).toBe(accessible);
  expect(loomBlockTextProps({id: 'a', numberOfLines: 2})).toMatchObject({nativeID: 'a', numberOfLines: 2});
});
