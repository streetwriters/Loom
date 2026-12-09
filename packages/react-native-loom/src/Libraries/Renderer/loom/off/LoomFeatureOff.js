/**
 * What a feature this app was built without leaves behind (integration/metro.js resolves the feature's modules to the
 * stand-ins in this folder): the first use of its API logs how to turn it on, once per feature.
 */
'use strict';

const warned = new Set();

const DOCS = 'See "Features" in the Loom docs.';

function warnOff(feature, what) {
  if (warned.has(feature)) {
    return;
  }
  warned.add(feature);
  const tooling = feature === 'enableReleaseTooling';
  const setting = tooling ? '"enableReleaseTooling": true' : `"features": ["${feature}"]`;
  console.warn(
    `Loom: ${what} ${tooling ? 'is release tooling, which this release build leaves out' : `is part of the "${feature}" feature, which this app is built without`}, so it does nothing.\n` +
      `To turn it on, add ${setting} to "loom" in package.json, or to the react-native-loom plugin's options in app.json (Expo); then rebuild the app.\n${DOCS}`,
  );
}

/** An object whose functions `names` warn and return undefined. */
function inert(feature, what, names) {
  const out = {};
  for (const name of names) {
    out[name] = function () {
      warnOff(feature, `${what}${name}`);
      return undefined;
    };
  }
  return out;
}

module.exports = {warnOff, inert};
