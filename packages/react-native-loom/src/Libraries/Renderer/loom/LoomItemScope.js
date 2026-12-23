/**
 * The item a component renders for, when a library shows items in recycled cells: `LoomHooks` keys a signal by it. A
 * library provides `ItemScope` around each cell and calls `useCells` when it renders one, with the functions that make a
 * cell's signals: `itemSignal`, `cellSignal` and `itemComputed`.
 */
'use strict';

const React = require('react');

const ItemScope = React.createContext(null);

const scope = {
  ItemScope,
  signals: null,
  useCells(signals) {
    scope.signals = signals;
  },
};

module.exports = scope;
