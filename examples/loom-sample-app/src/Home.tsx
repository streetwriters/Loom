import {Pressable, ScrollView, StyleSheet, Text, View} from 'react-native';
import {SafeAreaView} from 'react-native-safe-area-context';
import {Loom} from 'react-native-loom';
import {useTheme} from './theme';

export type ScreenId = 'signals' | 'list';

const features: {id: ScreenId; title: string; text: string}[] = [
  {id: 'signals', title: 'Signals', text: 'State that updates one text view, without rendering the component again.'},
  {id: 'list', title: 'LoomList', text: 'A list of 10,000 rows whose scrolling runs no JavaScript.'},
];

export default function Home({onOpen}: {onOpen: (id: ScreenId) => void}) {
  const theme = useTheme();
  const on = Loom.renderer === 'loom';

  return (
    <SafeAreaView style={[styles.root, {backgroundColor: theme.background}]}>
      <ScrollView contentContainerStyle={styles.content}>
        <Text style={[styles.title, {color: theme.text}]}>Loom sample</Text>

        <View style={[styles.card, {backgroundColor: theme.card, borderColor: theme.border}]}>
          <View style={styles.statusRow}>
            <View style={[styles.dot, {backgroundColor: on ? '#2fb380' : '#e0a030'}]} />
            <Text style={[styles.status, {color: theme.text}]}>
              {on ? 'Running on Loom' : 'Running on Fabric'}
            </Text>
          </View>
          <Info label="Renderer" value={Loom.renderer} theme={theme} />
          <Info label="JS renderer" value={Loom.jsRenderer} theme={theme} />
          <Info label="JavaScript thread" value={Loom.jsOnMainThread ? 'main' : 'background'} theme={theme} />
        </View>

        {features.map(f => (
          <Pressable
            key={f.id}
            onPress={() => onOpen(f.id)}
            accessibilityRole="button"
            style={({pressed}) => [
              styles.card,
              {backgroundColor: theme.card, borderColor: theme.border, opacity: pressed ? 0.7 : 1},
            ]}>
            <Text style={[styles.featureTitle, {color: theme.text}]}>{f.title} ›</Text>
            <Text style={[styles.featureText, {color: theme.muted}]}>{f.text}</Text>
          </Pressable>
        ))}
      </ScrollView>
    </SafeAreaView>
  );
}

function Info({label, value, theme}: {label: string; value: string; theme: ReturnType<typeof useTheme>}) {
  return (
    <View style={styles.infoRow}>
      <Text style={[styles.infoLabel, {color: theme.muted}]}>{label}</Text>
      <Text style={[styles.infoValue, {color: theme.text}]}>{value}</Text>
    </View>
  );
}

const styles = StyleSheet.create({
  root: {flex: 1},
  content: {padding: 20, gap: 12},
  title: {fontSize: 32, fontWeight: '700', marginBottom: 8},
  card: {borderRadius: 14, borderWidth: StyleSheet.hairlineWidth, padding: 16, gap: 6},
  statusRow: {flexDirection: 'row', alignItems: 'center', gap: 8, marginBottom: 6},
  dot: {width: 10, height: 10, borderRadius: 5},
  status: {fontSize: 17, fontWeight: '600'},
  infoRow: {flexDirection: 'row', justifyContent: 'space-between'},
  infoLabel: {fontSize: 15},
  infoValue: {fontSize: 15, fontWeight: '500'},
  featureTitle: {fontSize: 18, fontWeight: '600'},
  featureText: {fontSize: 15, lineHeight: 21},
});
