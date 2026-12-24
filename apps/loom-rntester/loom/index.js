// The Loom tab's modules, one per feature area. Registered into the RNTester list by scripts/sync-rntester.mjs, which
// points upstream's RNTesterListFbInternal at this file.
import * as React from 'react';
import {View} from 'react-native';
import renderer from './modules/renderer';
import folding from './modules/folding';
import state from './modules/state';
import lists from './modules/lists';
import motion from './modules/motion';
import paint from './modules/paint';
import layout from './modules/layout';
import startup from './modules/startup';
import settings from './modules/settings';
import libraries from './modules/libraries';
import tools from './modules/tools';
import regressions from './modules/regressions';

const modules = [renderer, folding, state, lists, motion, paint, layout, startup, settings, libraries, tools, regressions];

// Every example carries a zero-size marker, so a run can tell its example opened (and not an error screen, a blank screen or
// another example). It is absolute and has no size: it does not touch the example's layout, and every flavor has it.
const markerStyle = {position: 'absolute', width: 0, height: 0};
for (const module of modules) {
  for (const example of module.examples) {
    const render = example.render;
    const id = `loom-example-${module.moduleKey}/${example.name}`;
    example.render = (...args) => (
      <>
        <View testID={id} pointerEvents="none" style={markerStyle} />
        {render(...args)}
      </>
    );
  }
}

export const Components = modules.filter(module => module.examples.length > 0).map(module => ({key: module.moduleKey, module}));
export const APIs = [];
