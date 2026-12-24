// hiddenheavy: forty panels of twenty-five views each, one visible; the visible one changes sixty times. Logs how long
// the swaps take from the first setState to the last commit.
import React, {useEffect, useRef, useState} from 'react';
import {Text, View} from 'react-native';
import {Screen, useScreenReady} from '../components/common';
import {log} from '../bench/probe';

const PANELS = 40;
const SWAPS = 60;

function Panel({id, shown}: {id: number; shown: boolean}) {
  return (
    <View style={{display: shown ? 'flex' : 'none', flex: 1}} collapsable={false}>
      {Array.from({length: 25}, (_, i) => (
        <View key={i} style={{height: 18, flexDirection: 'row', backgroundColor: i % 2 ? '#eee' : '#ddd'}}>
          <Text style={{fontSize: 10}}>{`panel ${id} row ${i}`}</Text>
        </View>
      ))}
    </View>
  );
}

export function HiddenHeavyScreen() {
  useScreenReady('hiddenheavy', true);
  const [active, setActive] = useState(0);
  const start = useRef(0);
  const swaps = useRef(0);
  useEffect(() => {
    const id = setTimeout(() => {
      start.current = Date.now();
      setActive(1);
    }, 2500);
    return () => clearTimeout(id);
  }, []);
  // Each swap follows the previous commit from a timer: nested updates from layout effects are capped at fifty.
  useEffect(() => {
    if (start.current === 0) return;
    swaps.current += 1;
    if (swaps.current >= SWAPS) {
      log(`[bench] hiddenheavy ${JSON.stringify({swaps: swaps.current, ms: Date.now() - start.current})}`);
      return;
    }
    const id = setTimeout(() => setActive((swaps.current * 7 + 1) % PANELS), 0);
    return () => clearTimeout(id);
  }, [active]);
  return (
    <Screen>
      <>{Array.from({length: PANELS}, (_, i) => <Panel key={i} id={i} shown={i === active} />)}</>
    </Screen>
  );
}
