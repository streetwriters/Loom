// Every entry the observer APIs deliver over one scripted run, in order, for comparing the two flavors. Rendered over the
// app by `<scheme>://probe/observers`.
import * as React from 'react';
import {ScrollView, StyleSheet, Text, View} from 'react-native';

const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
const round = n => Math.round(n * 100) / 100;
const box = r => [r.x, r.y, r.width, r.height].map(round);
const names = list => [...list].map(node => node.id || node.nodeName);

export function ObserverCases({onResult}) {
  const [state, setState] = React.useState({
    width: 100, padding: 0, mounted: true, shown: true, items: ['a', 'b'], nested: [], root: true, wide: false,
  });
  const refs = React.useRef({}).current;
  const ref = name => node => {
    if (node != null) {
      refs[name] = node;
    }
  };

  React.useEffect(() => {
    let live = true;
    const log = [];
    const say = (kind, value) => log.push([kind, value]);
    const set = change => setState(before => ({...before, ...change}));

    const run = async () => {
      const step = async (name, action) => {
        say('step', name);
        await action();
        await wait(350);
      };
      const resize = label =>
        new ResizeObserver(entries =>
          say(label, entries.map(e => [
            e.target.id, box(e.contentRect),
            [e.borderBoxSize, e.contentBoxSize, e.devicePixelContentBoxSize].map(([s]) => [round(s.inlineSize), round(s.blockSize)]),
          ])));
      const intersect = (label, options) =>
        new IntersectionObserver(entries =>
          say(label, entries.map(e => [
            e.target.id, e.isIntersecting, round(e.intersectionRatio), box(e.boundingClientRect), box(e.intersectionRect), box(e.rootBounds),
          ])), options);
      const content = resize('resize content');
      const border = resize('resize border');
      const viewport = intersect('intersect', {threshold: [0, 0.5, 1]});
      const rooted = intersect('intersect root', {root: refs.scroll, rootMargin: '10px 0px 10% 0px', threshold: [0, 1]});
      const mutations = (label, target, options) => {
        const observer = new MutationObserver(records =>
          say(label, records.map(r => [r.target.id, names(r.addedNodes), names(r.removedNodes)])));
        observer.observe(target, options);
        return observer;
      };

      await step('observe resize', () => {
        content.observe(refs.box);
        content.observe(refs.child);
        border.observe(refs.box, {box: 'border-box'});
      });
      await step('nothing changes', () => set({}));
      await step('wider', () => set({width: 140}));
      await step('padding only', () => set({padding: 12}));
      await step('hidden', () => set({shown: false}));
      await step('shown', () => set({shown: true}));
      await step('grows from its own callback', () => {
        let grown = false;
        const loop = new ResizeObserver(() => {
          say('loop callback', round(refs.box.getBoundingClientRect().width));
          if (!grown) {
            grown = true;
            set({width: 180});
          }
        });
        loop.observe(refs.box);
        refs.loop = loop;
      });
      await step('unobserve one', () => {
        refs.loop.disconnect();
        content.unobserve(refs.child);
        set({width: 120});
      });

      await step('observe intersections', () => {
        viewport.observe(refs.box);
        viewport.observe(refs.row0);
        viewport.observe(refs.row5);
        rooted.observe(refs.row2);
        rooted.observe(refs.row5);
        viewport.observe(refs.inner);
      });
      await step('scroll a little', () => refs.scroll.scrollTo({y: 45, animated: false}));
      await step('scroll to the end', () => refs.scroll.scrollToEnd({animated: false}));
      await step('scroll back', () => refs.scroll.scrollTo({y: 0, animated: false}));

      await step('observe mutations', () => {
        refs.shallow = mutations('mutation', refs.list, {childList: true});
        refs.deep = mutations('mutation subtree', refs.outer, {childList: true, subtree: true});
      });
      await step('append', () => set({items: ['a', 'b', 'c']}));
      await step('remove the first', () => set({items: ['b', 'c']}));
      await step('reorder', () => set({items: ['c', 'b']}));
      await step('replace all', () => set({items: ['x', 'y']}));
      await step('nested', () => set({nested: ['n1', 'n2']}));
      await step('nested and list together', () => set({nested: ['n2'], items: ['x', 'y', 'z']}));
      await step('text only', () => set({wide: true}));
      await step('disconnect shallow', () => {
        refs.shallow.disconnect();
        set({items: ['x']});
      });

      await step('unmount what is observed', () => set({mounted: false}));
      await step('mount again', () => set({mounted: true}));
      [content, border, viewport, rooted, refs.deep].forEach(observer => observer.disconnect());
      await step('after disconnect', () => set({width: 200, items: ['q']}));
      if (live) {
        onResult({label: 'observers', log});
      }
    };
    const timer = setTimeout(() => run().catch(error => onResult({label: 'observers', error: String(error?.stack ?? error), log})), 1500);
    return () => {
      live = false;
      clearTimeout(timer);
    };
  }, [onResult, refs]);

  return (
    <View style={styles.cover} id="cover">
      <View id="outer" ref={ref('outer')} collapsable={false}>
        {state.mounted ? (
          <View
            id="box"
            ref={ref('box')}
            style={{width: state.width, padding: state.padding, borderWidth: 3, height: 80, display: state.shown ? 'flex' : 'none'}}>
            <View id="child" ref={ref('child')} style={styles.child} />
          </View>
        ) : null}
        <View id="list" ref={ref('list')}>
          {state.items.map(id => (
            <View key={id} id={id} style={styles.item}>
              {id === 'x' ? state.nested.map(n => <View key={n} id={n} style={styles.item} />) : null}
            </View>
          ))}
        </View>
        <View style={styles.shifted}>
          <View id="inner" ref={ref('inner')} style={styles.inner} />
        </View>
        <Text id="text">{state.wide ? 'after' : 'before'}</Text>
      </View>
      <ScrollView ref={ref('scroll')} style={styles.scroll} id="scroll">
        {[0, 1, 2, 3, 4, 5].map(i => (
          <View key={i} id={`row${i}`} ref={ref(`row${i}`)} style={styles.row} />
        ))}
      </ScrollView>
    </View>
  );
}

const styles = StyleSheet.create({
  cover: {position: 'absolute', top: 0, left: 0, right: 0, bottom: 0, backgroundColor: 'white', paddingTop: 60},
  child: {flex: 1, margin: 4},
  item: {height: 10, minWidth: 20},
  shifted: {position: 'absolute', top: 300, left: 33.3, width: 211.7, height: 90.1, alignItems: 'center', justifyContent: 'center'},
  inner: {width: 77.77, height: 33.33},
  scroll: {height: 150, flexGrow: 0},
  row: {height: 60, width: 200, marginBottom: 10},
});
