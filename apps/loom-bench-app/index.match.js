// The entry of the `match` variant (LOOM_BENCH_MATCH=1): the screens of the Nucleus bench app, on the libraries they need.
import {AppRegistry} from 'react-native';
import {App} from './src/match/App';
import {name as appName} from './app.json';

AppRegistry.registerComponent(appName, () => App);
