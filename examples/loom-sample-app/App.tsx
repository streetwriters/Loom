import {useEffect, useState} from 'react';
import {BackHandler, StatusBar, useColorScheme} from 'react-native';
import {SafeAreaProvider} from 'react-native-safe-area-context';
import Home, {type ScreenId} from './src/Home';
import ListScreen from './src/screens/ListScreen';
import SignalsScreen from './src/screens/SignalsScreen';

const screens = {signals: SignalsScreen, list: ListScreen};

export default function App() {
  const dark = useColorScheme() === 'dark';
  const [screen, setScreen] = useState<ScreenId | null>(null);

  useEffect(() => {
    if (screen === null) return;
    const sub = BackHandler.addEventListener('hardwareBackPress', () => {
      setScreen(null);
      return true;
    });
    return () => sub.remove();
  }, [screen]);

  const Screen = screen ? screens[screen] : null;
  return (
    <SafeAreaProvider>
      <StatusBar barStyle={dark ? 'light-content' : 'dark-content'} />
      {Screen ? <Screen onBack={() => setScreen(null)} /> : <Home onOpen={setScreen} />}
    </SafeAreaProvider>
  );
}
