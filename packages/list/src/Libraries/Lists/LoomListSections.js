/**
 * Sections and chrome (header, footer, empty) as rows of the one keyed sequence: the core has no section
 * paths, and an unchanged section object keeps its row objects, so the diff by identity skips it.
 *
 * @flow
 * @format
 */

'use strict';

const HEADER_ROW = Object.freeze({loomChrome: 'header'});
const FOOTER_ROW = Object.freeze({loomChrome: 'footer'});
const EMPTY_ROW = Object.freeze({loomChrome: 'empty'});

type SectionRows = {
  data: any,
  header: any,
  footer: any,
  rows: Array<any>,
};

/**
 * One flat array for `sections`: per section a header row, its items and a footer row. Row objects of a section whose
 * `data` array and header/footer flags are unchanged are reused, so a refetch of one section costs that section.
 */
function flattenSections(sections: $ReadOnlyArray<any>, cache: {current: any}, props: any): any {
  const previous: Map<any, SectionRows> = cache.current != null ? cache.current : new Map();
  const next: Map<any, SectionRows> = new Map();
  const rows: Array<any> = [];
  const sectionOf: Map<any, any> = new Map();
  const hasHeader = props.renderSectionHeader != null;
  const hasFooter = props.renderSectionFooter != null;
  for (let s = 0; s < sections.length; s++) {
    const section = sections[s];
    let entry = previous.get(section);
    if (entry == null || entry.data !== section.data || entry.header !== hasHeader || entry.footer !== hasFooter) {
      const sectionRows: Array<any> = [];
      const sectionKey = section.key != null ? String(section.key) : 's' + String(s);
      if (hasHeader) {
        sectionRows.push({loomSection: 'header', section, key: 'h:' + sectionKey});
      }
      const items = section.data ?? [];
      for (let i = 0; i < items.length; i++) {
        sectionRows.push({loomSection: 'item', section, item: items[i], indexInSection: i, key: null});
      }
      if (hasFooter) {
        sectionRows.push({loomSection: 'footer', section, key: 'f:' + sectionKey});
      }
      entry = {data: section.data, header: hasHeader, footer: hasFooter, rows: sectionRows};
    }
    next.set(section, entry);
    for (let r = 0; r < entry.rows.length; r++) {
      rows.push(entry.rows[r]);
      sectionOf.set(entry.rows[r], section);
    }
  }
  cache.current = next;
  return {
    rows,
    keyExtractor: (row: any, index: number): string => {
      if (row.key != null) {
        return row.key;
      }
      // An item's key is the app's key, prefixed by its section so equal item keys in two sections stay distinct.
      const section = row.section;
      const sectionKey = section.key != null ? String(section.key) : '';
      const inner =
        section.keyExtractor != null
          ? section.keyExtractor(row.item, row.indexInSection)
          : props.keyExtractor(row.item, row.indexInSection);
      return sectionKey + '/' + inner;
    },
    renderItem: (renderItem: any, renderHeader: any, renderFooter: any) => (info: any) => {
      const row = info.item;
      if (row.loomSection === 'header') {
        return renderHeader({section: row.section});
      }
      if (row.loomSection === 'footer') {
        return renderFooter({section: row.section});
      }
      const neighbour = (other: any) => (other != null && other.loomSection === 'item' ? other.item : undefined);
      return renderItem({
        item: row.item,
        index: row.indexInSection,
        previous: neighbour(info.previous),
        next: neighbour(info.next),
        section: row.section,
      });
    },
    getItemSpan: (userSpan: any) => (row: any, index: number) =>
      row.loomSection === 'header' || row.loomSection === 'footer'
        ? 'full'
        : userSpan != null
        ? userSpan(row.item, row.indexInSection)
        : 1,
    isStickyItem: (userSticky: any) => (row: any, index: number) =>
      (row.loomSection === 'header' && props.stickySectionHeaders === true) ||
      (userSticky != null && row.loomSection === 'item' && userSticky(row.item, row.indexInSection) === true),
  };
}

/** `rows` with the list's header, footer and empty rows added around them (they are full-span rows with reserved keys). */
function addChrome(rows: $ReadOnlyArray<any>, header: boolean, footer: boolean, empty: boolean): $ReadOnlyArray<any> {
  if (!header && !footer && !(empty && rows.length === 0)) {
    return rows;
  }
  const out: Array<any> = [];
  if (header) {
    out.push(HEADER_ROW);
  }
  if (rows.length === 0 && empty) {
    out.push(EMPTY_ROW);
  }
  for (let i = 0; i < rows.length; i++) {
    out.push(rows[i]);
  }
  if (footer) {
    out.push(FOOTER_ROW);
  }
  return out;
}

function isChrome(row: any): boolean {
  return row === HEADER_ROW || row === FOOTER_ROW || row === EMPTY_ROW;
}

module.exports = {flattenSections, addChrome, isChrome, HEADER_ROW, FOOTER_ROW, EMPTY_ROW};
