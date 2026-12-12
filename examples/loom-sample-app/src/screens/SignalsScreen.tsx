import {Pressable, StyleSheet, Text, View} from 'react-native';
import {useLoomComputed, useLoomSignal} from 'react-native-loom';
import {ScreenFrame} from '../ScreenFrame';
import {useTheme} from '../theme';

export default function SignalsScreen({onBack}: {onBack: () => void}) {
  const theme = useTheme();
  const likes = useLoomSignal(0);
  const popular = useLoomComputed(() => likes.value >= 10);

  return (
    <ScreenFrame
      title="Signals"
      intro="Pressing Like changes a signal. Loom updates the count's text view directly; the component renders again only when the badge appears or disappears."
      onBack={onBack}>
      <View style={styles.center}>
        <Text style={[styles.count, {color: theme.text}]}>{likes.value}</Text>
        <Text style={[styles.caption, {color: theme.muted}]}>likes</Text>
        {popular.value ? (
          <View style={[styles.badge, {backgroundColor: theme.accent}]}>
            <Text style={styles.badgeText}>Popular</Text>
          </View>
        ) : null}
        <View style={styles.buttons}>
          <Button label="Like" onPress={() => likes.value++} color={theme.accent} />
          <Button label="Reset" onPress={() => (likes.value = 0)} color={theme.muted} />
        </View>
      </View>
    </ScreenFrame>
  );
}

function Button({label, onPress, color}: {label: string; onPress: () => void; color: string}) {
  return (
    <Pressable
      onPress={onPress}
      accessibilityRole="button"
      style={({pressed}) => [styles.button, {backgroundColor: color, opacity: pressed ? 0.75 : 1}]}>
      <Text style={styles.buttonText}>{label}</Text>
    </Pressable>
  );
}

const styles = StyleSheet.create({
  center: {flex: 1, alignItems: 'center', justifyContent: 'center', gap: 8},
  count: {fontSize: 72, fontWeight: '700', fontVariant: ['tabular-nums']},
  caption: {fontSize: 17},
  badge: {borderRadius: 999, paddingHorizontal: 12, paddingVertical: 4},
  badgeText: {color: '#fff', fontWeight: '600'},
  buttons: {flexDirection: 'row', gap: 12, marginTop: 24},
  button: {borderRadius: 12, paddingHorizontal: 28, paddingVertical: 14},
  buttonText: {color: '#fff', fontSize: 17, fontWeight: '600'},
});
