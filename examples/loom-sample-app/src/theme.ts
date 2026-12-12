import {useColorScheme} from 'react-native';

export function useTheme() {
  const dark = useColorScheme() === 'dark';
  return dark
    ? {background: '#0f1115', card: '#1a1d24', text: '#f2f3f5', muted: '#9aa0ab', accent: '#7c9cff', border: '#2a2e37'}
    : {background: '#f6f7f9', card: '#ffffff', text: '#14161a', muted: '#5f6672', accent: '#3d5afe', border: '#e3e5ea'};
}

export type Theme = ReturnType<typeof useTheme>;
