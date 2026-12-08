// Text stress screen (`loombench://screen/glyphs`): ~1,200 absolute monospace Text leaves mounted once; every frame a
// requestAnimationFrame loop rewrites a few hundred of them (glyph, color, opacity) through each leaf's own useState,
// so only those leaves re-render.
// Plain React Native, so stock Fabric runs it as is. After a warm-up, one probe window of 6 s records frames and
// per-thread CPU (`frames label=glyphs`, `cpu label=glyphs`), then the screen logs `[glyphs] done`.
import React, {memo, useEffect, useState} from 'react';
import {StyleSheet, Text, View, useWindowDimensions} from 'react-native';
import {log, windowStart, windowStop} from '../bench/probe';

const CELL_W = 9;
const CELL_H = 15;
const PER_FRAME = 240;
const WARMUP_MS = 1500;
const WINDOW_MS = 6000;
const CHARS = 'ｱｲｳｴｵｶｷｸｹｺｻｼｽｾｿﾀﾁﾂﾃﾄ0123456789ABCDEFXYZ#$%&*+=<>';
const COLORS = ['#00ff66', '#33ff88', '#66ffaa', '#99ffcc', '#ccffee', '#ffffff', '#00cc55', '#009944'];

type Cell = {char: string; color: number; opacity: number};

function makeStore(count: number) {
  const cells: Cell[] = Array.from({length: count}, (_, i) => ({char: CHARS[i % CHARS.length], color: i % COLORS.length, opacity: 0.2}));
  const setters: Array<((cell: Cell) => void) | undefined> = new Array(count);
  return {
    cells,
    register: (index: number, setter: (cell: Cell) => void) => {
      setters[index] = setter;
      return () => {
        setters[index] = undefined;
      };
    },
    write(index: number, next: Cell) {
      const cur = cells[index];
      if (cur.char === next.char && cur.color === next.color && cur.opacity === next.opacity) {
        return;
      }
      cells[index] = next;
      setters[index]?.(next);
    },
  };
}
type Store = ReturnType<typeof makeStore>;

const Glyph = memo(function Glyph({store, index, left, top}: {store: Store; index: number; left: number; top: number}) {
  const [cell, setCell] = useState(() => store.cells[index]);
  useEffect(() => store.register(index, setCell), [store, index]);
  return (
    <Text numberOfLines={1} style={[styles.glyph, {left, top, color: COLORS[cell.color], opacity: cell.opacity}]}>
      {cell.char}
    </Text>
  );
});

export function Glyphs() {
  const {width, height} = useWindowDimensions();
  const cols = Math.floor(width / CELL_W);
  const rows = Math.min(Math.floor(height / CELL_H), Math.ceil(1200 / cols));
  const count = cols * rows;
  const [store] = React.useState(() => makeStore(count));

  useEffect(() => {
    let frame = 0;
    let seed = 1;
    const random = () => {
      seed = (seed * 1103515245 + 12345) & 0x7fffffff;
      return seed / 0x7fffffff;
    };
    const heads = Array.from({length: cols}, () => Math.floor(random() * rows));
    let start = 0;
    let phase: 'warmup' | 'window' | 'done' = 'warmup';
    let raf = 0;
    const begin = setTimeout(() => {
      raf = requestAnimationFrame(tick);
    }, 100);
    try {
      // The native splash is up until JS hides it; the rain starts a tick later so the first frame shows.
      // eslint-disable-next-line @typescript-eslint/no-var-requires
      require('react-native-bootsplash').hide({fade: false});
    } catch {}
    function tick(now: number) {
      if (start === 0) {
        start = now;
      }
      if (phase === 'warmup' && now - start >= WARMUP_MS) {
        phase = 'window';
        windowStart('glyphs');
      } else if (phase === 'window' && now - start >= WARMUP_MS + WINDOW_MS) {
        phase = 'done';
        windowStop('glyphs');
        log(`[glyphs] done cells=${count} perFrame=${PER_FRAME} frames=${frame}`);
        return;
      }
      frame++;
      // Rain: each column's head advances, brightens; the cells behind it fade. Then random rewrites up to the budget.
      let writes = 0;
      for (let c = 0; c < cols && writes < PER_FRAME; c++) {
        if (random() < 0.5) {
          continue;
        }
        heads[c] = (heads[c] + 1) % rows;
        const head = heads[c] * cols + c;
        store.write(head, {char: CHARS[Math.floor(random() * CHARS.length)], color: 5, opacity: 1});
        const tail = ((heads[c] + rows - 6) % rows) * cols + c;
        store.write(tail, {char: store.cells[tail].char, color: Math.floor(random() * 5), opacity: 0.35});
        writes += 2;
      }
      while (writes < PER_FRAME) {
        const index = Math.floor(random() * count);
        store.write(index, {char: CHARS[Math.floor(random() * CHARS.length)], color: Math.floor(random() * COLORS.length), opacity: 0.2 + random() * 0.6});
        writes++;
      }
      raf = requestAnimationFrame(tick);
    }
    return () => {
      clearTimeout(begin);
      cancelAnimationFrame(raf);
    };
  }, [store, cols, rows, count]);

  const glyphs = [];
  for (let i = 0; i < count; i++) {
    glyphs.push(<Glyph key={i} store={store} index={i} left={(i % cols) * CELL_W} top={Math.floor(i / cols) * CELL_H} />);
  }
  return <View style={styles.root}>{glyphs}</View>;
}

const styles = StyleSheet.create({
  root: {flex: 1, backgroundColor: '#000'},
  glyph: {position: 'absolute', width: CELL_W, height: CELL_H, fontSize: 13, fontFamily: 'Menlo', textAlign: 'center', textShadowColor: '#00ff66', textShadowRadius: 4},
});
