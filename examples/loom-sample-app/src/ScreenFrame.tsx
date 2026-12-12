import type {ReactNode} from 'react';
import {Pressable, StyleSheet, Text, View} from 'react-native';
import {SafeAreaView} from 'react-native-safe-area-context';
import {useTheme} from './theme';

export function ScreenFrame({
  title,
  intro,
  onBack,
  children,
}: {
  title: string;
  intro: string;
  onBack: () => void;
  children: ReactNode;
}) {
  const theme = useTheme();
  return (
    <SafeAreaView style={[styles.root, {backgroundColor: theme.background}]}>
      <View style={styles.header}>
        <Pressable onPress={onBack} hitSlop={12} accessibilityRole="button">
          <Text style={[styles.back, {color: theme.accent}]}>‹ Back</Text>
        </Pressable>
        <Text style={[styles.title, {color: theme.text}]}>{title}</Text>
        <Text style={[styles.intro, {color: theme.muted}]}>{intro}</Text>
      </View>
      <View style={styles.body}>{children}</View>
    </SafeAreaView>
  );
}

const styles = StyleSheet.create({
  root: {flex: 1},
  header: {paddingHorizontal: 20, paddingTop: 8, paddingBottom: 12, gap: 6},
  back: {fontSize: 17, fontWeight: '500'},
  title: {fontSize: 28, fontWeight: '700', marginTop: 8},
  intro: {fontSize: 15, lineHeight: 21},
  body: {flex: 1},
});
