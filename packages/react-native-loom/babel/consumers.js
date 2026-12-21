/**
 * The React Native components that take an element (their children, or a prop's element or render function) and only
 * render it: they never read its props or type, count it or clone it. An element handed to one of these is not
 * observable, so it can be a folded block. Everything else (app and library components) can read or clone what it is
 * given, which a block must not be.
 *
 * `file` is the source (or sources) each entry was verified against, in react-native or in Loom's own overrides; a change to it needs
 * the entry checked again (tests/babel-consumers.test.js fails on the constructs that read an element). `props` are the
 * props taking an element or a render function; `unless` are props that make the component clone its children.
 */
module.exports = {
  View: {file: 'Libraries/Components/View/View.js', props: []},
  Text: {file: 'Libraries/Text/Text.js', props: []},
  ScrollView: {
    file: 'Libraries/Components/ScrollView/ScrollView.js',
    props: [],
    unless: ['stickyHeaderIndices', 'StickyHeaderComponent'],
    allow: ['cloneElement', 'Children.toArray'], // refreshControl is cloned (never a folded element); toArray only re-keys
  },
  FlatList: {
    file: 'Libraries/Lists/FlatList.js',
    props: ['renderItem', 'ListHeaderComponent', 'ListFooterComponent', 'ListEmptyComponent', 'ItemSeparatorComponent'],
    unless: ['stickyHeaderIndices'],
  },
  SectionList: {
    file: 'Libraries/Lists/SectionList.js',
    props: ['renderItem', 'renderSectionHeader', 'renderSectionFooter', 'ListHeaderComponent', 'ListFooterComponent', 'ListEmptyComponent', 'ItemSeparatorComponent', 'SectionSeparatorComponent'],
    unless: ['stickyHeaderIndices'],
  },
  VirtualizedList: {
    file: 'Libraries/Lists/VirtualizedList.js',
    props: ['renderItem', 'ListHeaderComponent', 'ListFooterComponent', 'ListEmptyComponent', 'ItemSeparatorComponent'],
    unless: ['stickyHeaderIndices'],
  },
  Pressable: {file: 'Libraries/Components/Pressable/Pressable.js', props: []},
  KeyboardAvoidingView: {file: 'Libraries/Components/Keyboard/KeyboardAvoidingView.js', props: []},
  SafeAreaView: {file: 'Libraries/Components/SafeAreaView/SafeAreaView.js', props: []},
  Modal: {file: 'Libraries/Modal/Modal.js', props: []},
  RefreshControl: {file: 'Libraries/Components/RefreshControl/RefreshControl.js', props: []},
  ImageBackground: {file: 'Libraries/Image/ImageBackground.js', props: []},
  // createAnimatedComponent passes children through; its props walk reads values, not elements.
  'Animated.View': {file: ['Libraries/Animated/createAnimatedComponent.js', 'Libraries/Animated/components/AnimatedView.js'], props: []},
  'Animated.Text': {file: ['Libraries/Animated/createAnimatedComponent.js', 'Libraries/Animated/components/AnimatedText.js'], props: []},
  'Animated.Image': {file: ['Libraries/Animated/createAnimatedComponent.js', 'Libraries/Animated/components/AnimatedImage.js'], props: []},
  'Animated.ScrollView': {
    file: ['Libraries/Animated/createAnimatedComponent.js', 'Libraries/Animated/components/AnimatedScrollView.js'],
    props: [],
    unless: ['stickyHeaderIndices', 'StickyHeaderComponent'],
    allow: ['cloneElement'], // the refreshControl, never a folded element
  },
  'Animated.FlatList': {
    file: ['Libraries/Animated/createAnimatedComponent.js', 'Libraries/Animated/components/AnimatedFlatList.js'],
    props: ['renderItem', 'ListHeaderComponent', 'ListFooterComponent', 'ListEmptyComponent', 'ItemSeparatorComponent'],
    unless: ['stickyHeaderIndices'],
  },
  'Animated.SectionList': {
    file: ['Libraries/Animated/createAnimatedComponent.js', 'Libraries/Animated/components/AnimatedSectionList.js'],
    props: ['renderItem', 'renderSectionHeader', 'renderSectionFooter', 'ListHeaderComponent', 'ListFooterComponent', 'ListEmptyComponent', 'ItemSeparatorComponent', 'SectionSeparatorComponent'],
    unless: ['stickyHeaderIndices'],
  },
  TouchableOpacity: {file: 'Libraries/Components/Touchable/TouchableOpacity.js', props: []},
};
