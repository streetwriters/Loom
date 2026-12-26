import React from 'react';
import {Image, Pressable, StyleSheet, Text, TextInput, View} from 'react-native';
import {LoomList} from '@react-native-loom/list';
import {PHOTOS} from './images';
import {colors, text} from './styles';

type Message = {id: string; mine: boolean; text: string; attachment: {ratio: number; url: number} | null};
const messages: Message[] = require('./data/chat-thread.json');

function TextMessage({item}: {item: Message}) {
  return (
    <View style={[styles.message, {justifyContent: item.mine ? 'flex-end' : 'flex-start'}]}>
      <Text style={[text.body, styles.bubble, {backgroundColor: item.mine ? '#0a7ea4' : colors.line, color: item.mine ? '#ffffff' : colors.text}]}>{item.text}</Text>
    </View>
  );
}
function ImageMessage({item}: {item: Message}) {
  return (
    <View style={[styles.message, {justifyContent: item.mine ? 'flex-end' : 'flex-start'}]}>
      <View style={[styles.bubble, {backgroundColor: item.mine ? '#0a7ea4' : colors.line}]}>
        <Image source={PHOTOS[item.attachment!.url % PHOTOS.length]} style={[styles.image, {aspectRatio: item.attachment!.ratio}]} />
      </View>
    </View>
  );
}
const renderMessage = ({item}: {item: Message}) => (item.attachment ? <ImageMessage item={item} /> : <TextMessage item={item} />);
const keyOf = (m: Message) => m.id;
const typeOf = (m: Message) => (m.attachment ? 'image' : 'text');

export function ChatThread() {
  return (
    <View style={styles.screen}>
      <LoomList
        nativeID="bench-list"
        style={styles.fill}
        data={messages}
        keyExtractor={keyOf}
        getItemType={typeOf}
        renderItem={renderMessage}
        estimatedItemSize={70}
        alignItemsAtEnd
        maintainScrollAtEnd
        initialScrollIndex={messages.length - 1}
        initialScrollAlign="end"
      />
      <View style={styles.composer}>
        <TextInput multiline placeholder="Message" placeholderTextColor={colors.sub} style={styles.input} />
        <Pressable style={styles.button}>
          <Text style={styles.buttonText}>Send</Text>
        </Pressable>
      </View>
    </View>
  );
}

const styles = StyleSheet.create({
  screen: {flex: 1, backgroundColor: colors.background},
  fill: {flex: 1},
  message: {flexDirection: 'row', paddingVertical: 3, paddingHorizontal: 10},
  bubble: {borderRadius: 16, maxWidth: '78%', padding: 10},
  image: {borderRadius: 10, width: 200, height: 'auto', backgroundColor: colors.line},
  composer: {flexDirection: 'row', alignItems: 'flex-end', backgroundColor: colors.surface, borderTopWidth: 1, borderTopColor: colors.line, gap: 8, paddingVertical: 8, paddingHorizontal: 10},
  input: {backgroundColor: colors.background, borderRadius: 20, color: colors.text, flex: 1, fontSize: 16, maxHeight: 120, minHeight: 40, paddingVertical: 8, paddingHorizontal: 14},
  button: {backgroundColor: '#0a7ea4', borderRadius: 8, paddingVertical: 10, paddingHorizontal: 16},
  buttonText: {color: '#ffffff', fontSize: 14, fontWeight: '600'},
});
