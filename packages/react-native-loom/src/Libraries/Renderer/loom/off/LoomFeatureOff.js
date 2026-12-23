/**
 * What release tooling leaves behind in a release build without it (the stand-ins in this folder): the first use of its
 * API logs how to turn it on.
 */
'use strict';

let warned = false;

function warnOff(what) {
  if (warned) {
    return;
  }
  warned = true;
  console.warn(
    `Loom: ${what} is release tooling, which this release build leaves out, so it does nothing.\n` +
      `To turn it on, add "enableReleaseTooling": true to "loom" in package.json, or to the react-native-loom plugin's options in app.json (Expo); then rebuild the app.`,
  );
}

/** An object whose functions `names` warn and return undefined, or what the function of that name in `results` returns. */
function inert(what, names, results = {}) {
  const out = {};
  for (const name of names) {
    out[name] = function () {
      warnOff(`${what}${name}`);
      return results[name]?.();
    };
  }
  return out;
}

module.exports = {warnOff, inert};
