import React from 'react';
import Svg, {G, Line, Rect} from 'react-native-svg';

const ROWS = [34, 48, 62];
const COLS = [54, 68, 82];

/** The Loom logo: the app icon with `tile`, the bare weave for the splash screen. */
export function LoomMark({size = 44, tile = true}: {size?: number; tile?: boolean}) {
  const weave = (
    <G strokeLinecap="round">
      {ROWS.map(y => (
        <Line key={y} x1="6" y1={y} x2="88" y2={y} stroke="#E6EDF5" strokeWidth="6" />
      ))}
      {COLS.map(x => (
        <React.Fragment key={x}>
          <Line x1={x} y1="22" x2={x} y2="74" stroke="#20232A" strokeWidth="14" />
          <Line x1={x} y1="22" x2={x} y2="74" stroke="#61DAFB" strokeWidth="8" />
        </React.Fragment>
      ))}
    </G>
  );
  if (tile) {
    // The app icon, drawn as on the website: bars pass over and under the columns.
    const cut = '#20232A';
    const bar = '#E6EDF5';
    const accent = '#61DAFB';
    const stroke = (x1: number, y1: number, x2: number, y2: number, color: string, width: number, key: string) => (
      <Line key={key} x1={x1} y1={y1} x2={x2} y2={y2} stroke={color} strokeWidth={width} />
    );
    const weaveTile = (
      <>
        <G strokeLinecap="round" fill="none">
          {ROWS.map(y => stroke(6, y, 44, y, bar, 4, `l${y}`))}
          {COLS.map(x => (
            <React.Fragment key={x}>
              {stroke(x, 22, x, 74, cut, 14, `c${x}`)}
              {stroke(x, 22, x, 74, accent, 8, `a${x}`)}
            </React.Fragment>
          ))}
          {ROWS.map(y => (
            <React.Fragment key={y}>
              {stroke(44, y, 88, y, cut, 14, `rc${y}`)}
              {stroke(44, y, 88, y, bar, 8, `ra${y}`)}
            </React.Fragment>
          ))}
        </G>
        <G strokeLinecap="butt" fill="none">
          {[
            [54, 26, 42],
            [82, 26, 42],
            [68, 40, 56],
            [54, 54, 70],
            [82, 54, 70],
          ].map(([x, y1, y2]) => (
            <React.Fragment key={`${x}-${y1}`}>
              {stroke(x, y1, x, y2, cut, 14, `o${x}${y1}`)}
              {stroke(x, y1, x, y2, accent, 8, `p${x}${y1}`)}
            </React.Fragment>
          ))}
        </G>
      </>
    );
    return (
      <Svg width={size} height={size} viewBox="0 0 128 128">
        <Rect x="0.75" y="0.75" width="126.5" height="126.5" rx="28" fill="#20232A" stroke="#3A3F4B" strokeWidth="1.5" />
        <G transform="translate(16 16)">{weaveTile}</G>
      </Svg>
    );
  }
  return (
    <Svg width={size} height={(size * 63) / 92} viewBox="2 17 92 63">
      {weave}
    </Svg>
  );
}
