/**
 * @format
 * @oncall react_native
 */

'use strict';

const {flattenSections} = require('../LoomListSections');

describe('flattenSections', () => {
  const props = {renderSectionHeader: () => null};

  it('flattens a header and the items of each section', () => {
    const sections = [
      {key: 'x', data: [1, 2]},
      {key: 'y', data: [3]},
    ];
    const {rows} = flattenSections(sections, {current: null}, props);
    expect(rows.map((row) => row.loomSection)).toEqual(['header', 'item', 'item', 'header', 'item']);
  });

  it('reuses the row objects of a section whose data did not change', () => {
    const cache = {current: null};
    const x = {key: 'x', data: [1, 2]};
    const first = flattenSections([x, {key: 'y', data: [3]}], cache, props).rows;
    const second = flattenSections([x, {key: 'y', data: [3, 4]}], cache, props).rows;
    expect(second[0]).toBe(first[0]);
    expect(second[1]).toBe(first[1]);
    expect(second[2]).toBe(first[2]);
  });

  it('keeps header keys apart when a section without a key moves', () => {
    const cache = {current: null};
    const a = {data: [1]};
    const first = flattenSections([a], cache, props).rows;
    const rows = flattenSections([{data: [2]}, a], cache, props).rows;
    expect(rows.filter(row => row.key !== null).map(row => row.key)).toEqual(['h:s0', 'h:s1']);
    expect(rows[3]).toBe(first[1]);
  });
});
