import {StyleSheet, Text, View} from 'react-native';
import {LoomList} from 'react-native-loom';
import {ScreenFrame} from '../ScreenFrame';
import {useTheme} from '../theme';

type Contact = {id: string; name: string; email: string; initials: string; hue: number};

const first = ['Ada', 'Grace', 'Alan', 'Linus', 'Margaret', 'Dennis', 'Barbara', 'Ken', 'Radia', 'Edsger'];
const last = ['Lovelace', 'Hopper', 'Turing', 'Torvalds', 'Hamilton', 'Ritchie', 'Liskov', 'Thompson', 'Perlman', 'Dijkstra'];

const contacts: Contact[] = Array.from({length: 10000}, (_, i) => {
  const f = first[i % first.length];
  const l = last[Math.floor(i / first.length) % last.length];
  return {
    id: String(i),
    name: `${f} ${l}`,
    email: `${f}.${l}${i}@example.com`.toLowerCase(),
    initials: f[0] + l[0],
    hue: (i * 37) % 360,
  };
});

export default function ListScreen({onBack}: {onBack: () => void}) {
  const theme = useTheme();
  return (
    <ScreenFrame
      title="LoomList"
      intro="10,000 rows. Native binds each recycled row to its item as you scroll, so no JavaScript runs while scrolling."
      onBack={onBack}>
      <LoomList
        data={contacts}
        keyExtractor={c => c.id}
        estimatedItemSize={68}
        renderItem={({item}) => (
          <View style={[styles.row, {borderBottomColor: theme.border}]}>
            <View style={[styles.avatar, {backgroundColor: `hsl(${item.hue}, 55%, 55%)`}]}>
              <Text style={styles.initials}>{item.initials}</Text>
            </View>
            <View style={styles.text}>
              <Text style={[styles.name, {color: theme.text}]}>{item.name}</Text>
              <Text style={[styles.email, {color: theme.muted}]}>{item.email}</Text>
            </View>
          </View>
        )}
      />
    </ScreenFrame>
  );
}

const styles = StyleSheet.create({
  row: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: 12,
    paddingHorizontal: 20,
    paddingVertical: 12,
    borderBottomWidth: StyleSheet.hairlineWidth,
  },
  avatar: {width: 44, height: 44, borderRadius: 22, alignItems: 'center', justifyContent: 'center'},
  initials: {color: '#fff', fontWeight: '700'},
  text: {flex: 1, gap: 2},
  name: {fontSize: 16, fontWeight: '600'},
  email: {fontSize: 14},
});
