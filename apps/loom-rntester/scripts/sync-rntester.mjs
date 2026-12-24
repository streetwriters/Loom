#!/usr/bin/env node
// Copies the pinned upstream RNTester sources into upstream/: js/ (the examples), .maestro/, visual-tests/ and the
// test libraries. Usage: node scripts/sync-rntester.mjs [path to packages/rn-tester of a react-native checkout]
// The checkout's version must equal react-native's version in package.json, so the examples match the tree under test.
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';

const app = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const source = path.resolve(process.argv[2] ?? process.env.RNTESTER_SRC ?? '/Volumes/Data/rn-mono-088/packages/rn-tester');
const wanted = JSON.parse(fs.readFileSync(path.join(app, 'package.json'), 'utf8')).dependencies['react-native'];
const found = JSON.parse(fs.readFileSync(path.join(source, 'package.json'), 'utf8')).version;
if (found !== wanted) {
  console.error(`rn-tester is ${found}, the app uses react-native ${wanted}`);
  process.exit(1);
}
const out = path.join(app, 'upstream');
fs.rmSync(out, {recursive: true, force: true});
const copy = (from, to) => fs.existsSync(from) && fs.cpSync(from, path.join(out, to), {recursive: true, filter: s => !s.includes('node_modules')});
copy(path.join(source, 'js'), 'js');
copy(path.join(source, '.maestro'), '.maestro');
copy(path.join(source, 'visual-tests'), 'visual-tests');
for (const name of ['ReportFullyDrawnView', 'NativeModuleExample', 'NativeComponentExample', 'NativeCxxModuleExample']) {
  copy(path.join(source, name), name);
}
copy(path.join(source, 'RCTTest/RCTSnapshotNativeComponent.js'), 'RCTTest/RCTSnapshotNativeComponent.js');
copy(path.join(source, 'android/app/src/main/java/com/facebook/react/uiapp/component'), 'android/component');
copy(path.join(source, 'RNTester/NativeExampleViews'), 'NativeExampleViews');
copy(path.join(source, '../react-native-test-library/common'), 'test-library/common');
copy(path.join(source, '../react-native-test-library/apple'), 'test-library/apple');
fs.writeFileSync(path.join(out, 'package.json'), JSON.stringify({name: 'rn-tester-upstream', version: found, description: 'RNTester upstream sources'}, null, 2) + '\n');
const rewrite = (file, from, to) => {
  const target = path.join(out, file);
  fs.writeFileSync(target, fs.readFileSync(target, 'utf8').replace(from, to));
};
// An import that only resolves inside the react-native repository.
rewrite('NativeComponentExample/js/MyLegacyViewNativeComponent.js', '../../../react-native/', 'react-native/');
// Loaded with the example, not with the app: the app does not link its native module.
rewrite(
  'js/examples/PushNotificationIOS/PushNotificationIOSExample.js',
  "import PushNotificationIOS from 'react-native/Libraries/PushNotificationIOS/PushNotificationIOS';",
  "import {PushNotificationIOS} from 'react-native';",
);
// The native flavor's deep links (rntester-native://) are accepted next to rntester:// and rntester-legacy://.
const shared = path.join(out, 'js/RNTesterAppShared.js');
fs.writeFileSync(shared, fs.readFileSync(shared, 'utf8').replace('rntester(-legacy)?:', 'rntester(-legacy|-native)?:'));
// The Loom tab's modules (loom/) join the list through upstream's own extension point, so no upstream file is edited.
fs.writeFileSync(
  path.join(out, 'js/utils/RNTesterListFbInternal.js'),
  "export {Components, APIs} from '../../../loom/index';\n",
);
const excluded = JSON.parse(fs.readFileSync(path.join(app, 'excluded-examples.json'), 'utf8'));
const examples = fs.readdirSync(path.join(out, 'js/examples')).filter(name => fs.statSync(path.join(out, 'js/examples', name)).isDirectory());
console.log(`synced ${examples.length} examples (${Object.keys(excluded).length} excluded) from rn-tester ${found}`);
