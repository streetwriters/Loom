/**
 * What a feature package the app does not install leaves behind (the stand-in modules of the feature packages, and the
 * release-tooling stand-ins in this folder): the first use of its API logs how to install it, once per feature.
 */
'use strict';

const warned = new Set();

const DOCS = 'See "Feature packages" in the Loom docs.';

const PACKAGES = {
  lists: '@react-native-loom/list',
  paint: '@react-native-loom/paint',
  startup: '@react-native-loom/startup',
  transitions: '@react-native-loom/transitions',
};

function warnOff(feature, what) {
  if (warned.has(feature)) {
    return;
  }
  warned.add(feature);
  if (feature === 'enableReleaseTooling') {
    console.warn(
      `Loom: ${what} is release tooling, which this release build leaves out, so it does nothing.\n` +
        `To turn it on, add "enableReleaseTooling": true to "loom" in package.json, or to the react-native-loom plugin's options in app.json (Expo); then rebuild the app.\n${DOCS}`,
    );
    return;
  }
  const name = PACKAGES[feature] ?? feature;
  console.warn(`Loom: ${what} comes from ${name}, which this app does not install, so it does nothing.\nInstall it and rebuild the app: npm install ${name}\n${DOCS}`);
}

/** An object whose functions `names` warn and return undefined, or what the function of that name in `results` returns. */
function inert(feature, what, names, results = {}) {
  const out = {};
  for (const name of names) {
    out[name] = function () {
      warnOff(feature, `${what}${name}`);
      return results[name]?.();
    };
  }
  return out;
}

module.exports = {warnOff, inert};
