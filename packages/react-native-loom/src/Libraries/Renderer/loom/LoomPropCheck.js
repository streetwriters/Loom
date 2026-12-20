/**
 * Development only: style values native would drop or misread, reported with the component that passed them and
 * the line of its JSX. Fabric and Loom drop an invalid value silently; this names it once per site.
 */
'use strict';

const {processColor} = require('./LoomRNContract');
// Loaded on the first check: the style attribute table reads native view configs.
let flattenStyle = null;
let StyleAttributes = null;
function load() {
  if (StyleAttributes === null) {
    flattenStyle = require('../../StyleSheet/flattenStyle').default;
    StyleAttributes = require('../../Components/View/ReactNativeStyleAttributes').default;
  }
}

const COLOR = 1;
const NUMBER = 2;
const LENGTH = 3; // a number, a percentage or 'auto'

const KINDS = Object.create(null);
for (const key of [
  'color',
  'backgroundColor',
  'borderColor',
  'borderTopColor',
  'borderRightColor',
  'borderBottomColor',
  'borderLeftColor',
  'borderStartColor',
  'borderEndColor',
  'borderBlockColor',
  'borderBlockStartColor',
  'borderBlockEndColor',
  'tintColor',
  'overlayColor',
  'shadowColor',
  'textShadowColor',
  'textDecorationColor',
  'outlineColor',
]) {
  KINDS[key] = COLOR;
}
for (const key of [
  'opacity',
  'zIndex',
  'elevation',
  'flexGrow',
  'flexShrink',
  'borderWidth',
  'borderTopWidth',
  'borderRightWidth',
  'borderBottomWidth',
  'borderLeftWidth',
  'borderStartWidth',
  'borderEndWidth',
  'fontSize',
  'lineHeight',
  'letterSpacing',
  'lineSpacing',
  'shadowOpacity',
  'shadowRadius',
  'textShadowRadius',
  'outlineWidth',
  'outlineOffset',
]) {
  KINDS[key] = NUMBER;
}
for (const key of [
  'width',
  'height',
  'minWidth',
  'minHeight',
  'maxWidth',
  'maxHeight',
  'top',
  'right',
  'bottom',
  'left',
  'start',
  'end',
  'inset',
  'flexBasis',
  'margin',
  'marginTop',
  'marginRight',
  'marginBottom',
  'marginLeft',
  'marginStart',
  'marginEnd',
  'marginHorizontal',
  'marginVertical',
  'padding',
  'paddingTop',
  'paddingRight',
  'paddingBottom',
  'paddingLeft',
  'paddingStart',
  'paddingEnd',
  'paddingHorizontal',
  'paddingVertical',
  'gap',
  'rowGap',
  'columnGap',
  'borderRadius',
  'borderTopLeftRadius',
  'borderTopRightRadius',
  'borderBottomLeftRadius',
  'borderBottomRightRadius',
]) {
  KINDS[key] = LENGTH;
}

const ENUMS = {
  position: ['absolute', 'relative', 'static', 'sticky'],
  display: ['flex', 'none', 'contents'],
  flexDirection: ['row', 'column', 'row-reverse', 'column-reverse'],
  flexWrap: ['wrap', 'nowrap', 'wrap-reverse'],
  justifyContent: ['flex-start', 'flex-end', 'center', 'space-between', 'space-around', 'space-evenly'],
  alignItems: ['flex-start', 'flex-end', 'center', 'stretch', 'baseline'],
  alignSelf: ['auto', 'flex-start', 'flex-end', 'center', 'stretch', 'baseline'],
  alignContent: ['flex-start', 'flex-end', 'center', 'stretch', 'space-between', 'space-around', 'space-evenly'],
  overflow: ['visible', 'hidden', 'scroll'],
  textAlign: ['auto', 'left', 'right', 'center', 'justify'],
};

const LENGTH_STRING = /^-?(\d+\.?\d*|\.\d+)(%|px)?$/;
/** Style math (`'50vw'`, `'calc(100vh - 80)'`, `'max(env(safe-area-inset-bottom), 12)'`): native reads and checks it. */
const MATH_STRING = /\d(vw|vh|vmin|vmax)\b|\b(env|min|max|clamp|calc)\(/;

const EASINGS = ['linear', 'ease', 'ease-in', 'ease-out', 'ease-in-out'];
const TRANSITION_PROPERTIES = ['all', 'layout', 'opacity', 'backgroundColor', 'borderRadius', 'borderColor', 'transform', 'color'];
const STATE_KEYS = [
  ':pressed',
  ':focused',
  ':hovered',
  ':focusWithin',
  ':disabled',
  ':selected',
  ':checked',
  ':placeholderShown',
  ':stuck',
];

/** Why a `transition` value is invalid, or null. */
function transitionProblem(value) {
  if (typeof value === 'number') {
    return Number.isFinite(value) && value >= 0 ? null : 'a duration of 0 or more milliseconds';
  }
  if (Array.isArray(value)) {
    for (let i = 0; i < value.length; i++) {
      const entry = value[i];
      if (entry === null || typeof entry !== 'object' || Array.isArray(entry)) {
        return `entry ${i} as {duration, delay, easing, properties} (got ${describe(entry)})`;
      }
      const inner = transitionProblem(entry);
      if (inner !== null) {
        return `entry ${i} with ${inner}`;
      }
    }
    return null;
  }
  if (value === null || typeof value !== 'object') {
    return 'a duration in milliseconds, {duration, delay, easing, properties}, or an array of those';
  }
  for (const key in value) {
    if (key !== 'duration' && key !== 'delay' && key !== 'easing' && key !== 'properties') {
      return `only duration, delay, easing and properties (not "${key}")`;
    }
  }
  for (const key of ['duration', 'delay']) {
    const ms = value[key];
    if (ms !== undefined && !(typeof ms === 'number' && Number.isFinite(ms) && ms >= 0)) {
      return `${key} as 0 or more milliseconds (got ${describe(ms)})`;
    }
  }
  const easing = value.easing;
  if (
    easing !== undefined &&
    !EASINGS.includes(easing) &&
    !(Array.isArray(easing) && easing.length === 4 && easing.every(n => typeof n === 'number' && Number.isFinite(n)))
  ) {
    return `easing as one of ${EASINGS.map(e => `'${e}'`).join(', ')} or a cubic-bezier [x1, y1, x2, y2] (got ${describe(easing)})`;
  }
  const properties = value.properties;
  if (properties !== undefined) {
    if (!Array.isArray(properties)) {
      return `properties as an array of ${TRANSITION_PROPERTIES.map(p => `'${p}'`).join(', ')}`;
    }
    const unknown = properties.find(p => !TRANSITION_PROPERTIES.includes(p));
    if (unknown !== undefined) {
      return `properties from ${TRANSITION_PROPERTIES.map(p => `'${p}'`).join(', ')} (got ${describe(unknown)})`;
    }
  }
  return null;
}

const WHEN_BOUNDS = ['minWidth', 'maxWidth', 'minHeight', 'maxHeight'];
const WHEN_CONDITIONS = [...WHEN_BOUNDS, 'colorScheme', 'reduceMotion'];

/** Why a state style (`':pressed'`) is invalid (its shape; its values are checked as styles), or null. */
function stateProblem(value) {
  if (typeof value !== 'object' || (Array.isArray(value) && value.some(v => v != null && typeof v !== 'object'))) {
    return 'a style object (or an array of them), applied while the view is in that state';
  }
  return null;
}

/** Why a `when` value is invalid (its shape; nested style values are checked as styles), or null. */
function whenProblem(value) {
  if (!Array.isArray(value)) {
    return 'an array of {minWidth, maxWidth, minHeight, maxHeight, style}';
  }
  if (value.length > 48) {
    return `at most 48 entries (got ${value.length})`;
  }
  for (let i = 0; i < value.length; i++) {
    const entry = value[i];
    if (entry == null || typeof entry !== 'object' || Array.isArray(entry)) {
      return `entry ${i} as {minWidth, maxWidth, minHeight, maxHeight, style} (got ${describe(entry)})`;
    }
    for (const key in entry) {
      if (key !== 'style' && !WHEN_CONDITIONS.includes(key)) {
        return `entry ${i} with only ${WHEN_CONDITIONS.join(', ')} and style (not "${key}")`;
      }
      const condition = entry[key];
      if (key === 'colorScheme') {
        if (condition !== undefined && condition !== 'light' && condition !== 'dark') {
          return `entry ${i} colorScheme as 'light' or 'dark' (got ${describe(condition)})`;
        }
      } else if (key === 'reduceMotion') {
        if (condition !== undefined && typeof condition !== 'boolean') {
          return `entry ${i} reduceMotion as true or false (got ${describe(condition)})`;
        }
      } else if (key !== 'style' && condition !== undefined && !(typeof condition === 'number' && Number.isFinite(condition))) {
        return `entry ${i} ${key} as a number of points (got ${describe(condition)})`;
      }
    }
    if (entry.style == null) {
      return `entry ${i} with a style to apply`;
    }
    if (!WHEN_CONDITIONS.some(key => entry[key] !== undefined)) {
      return `entry ${i} with at least one of ${WHEN_CONDITIONS.join(', ')} (without one it always applies)`;
    }
  }
  return null;
}

/** Why `value` is invalid for `key`, or null. */
const IS_NATIVE_VALUE = Symbol.for('react-native-loom.nativeValue');

function problem(key, value) {
  if (value == null) {
    return null;
  }
  if (typeof value === 'object' && value[IS_NATIVE_VALUE] === true) {
    return null; // a native source value (LoomSources.js checks where it may go)
  }
  if (key === 'transition') {
    return transitionProblem(value);
  }
  if (key === 'when') {
    return whenProblem(value);
  }
  if (STATE_KEYS.includes(key)) {
    return stateProblem(value);
  }
  const kind = KINDS[key];
  if (kind === COLOR) {
    if ((typeof value === 'string' || typeof value === 'number') && processColor(value) == null) {
      return 'a color';
    }
    return null;
  }
  if (kind === NUMBER) {
    return typeof value === 'number' && Number.isFinite(value) ? null : 'a number';
  }
  if (kind === LENGTH) {
    if (typeof value === 'number') {
      return Number.isFinite(value) ? null : 'a finite number';
    }
    if (typeof value === 'string' && (value === 'auto' || LENGTH_STRING.test(value))) {
      return null;
    }
    if (typeof value === 'string' && MATH_STRING.test(value)) {
      return key.startsWith('border')
        ? "a number: style math ('50vw', 'calc()', 'env()') works in layout lengths (width, margin, padding, inset...)"
        : null;
    }
    return typeof value === 'object' ? null : "a number, a percentage or 'auto'";
  }
  const allowed = ENUMS[key];
  if (allowed !== undefined && !allowed.includes(value)) {
    return 'one of ' + allowed.map(v => `'${v}'`).join(', ');
  }
  return null;
}

function nameOf(type) {
  if (type == null) {
    return null;
  }
  if (typeof type === 'string') {
    return type;
  }
  return type.displayName || type.name || (type.render != null ? type.render.displayName || type.render.name : null);
}

/** The JSX site of `fiber`'s element, as React formats an owner stack (`at Component (file:line:col)`). */
function jsxSite(fiber) {
  const error = fiber != null ? fiber._debugStack : null;
  if (error == null || typeof error.stack !== 'string') {
    return '';
  }
  let stack = error.stack;
  if (stack.startsWith('Error: react-stack-top-frame\n')) {
    stack = stack.slice(29);
  }
  let index = stack.indexOf('\n');
  if (index !== -1) {
    stack = stack.slice(index + 1);
  }
  index = stack.indexOf('react_stack_bottom_frame');
  if (index !== -1) {
    stack = stack.slice(0, stack.lastIndexOf('\n', index));
  }
  return stack.length > 0 ? '\n' + stack : '';
}

const reported = new Set();

function describe(value) {
  if (typeof value === 'string') {
    return JSON.stringify(value);
  }
  if (typeof value === 'number') {
    return String(value);
  }
  if (Array.isArray(value)) {
    return 'an array';
  }
  return value === null ? 'null' : typeof value === 'object' ? 'an object' : `a ${typeof value}`;
}

/** How to fix `value` for `key`, when there is a likely mistake. */
function hint(key, value) {
  const kind = KINDS[key];
  if (typeof value === 'string' && (kind === NUMBER || kind === LENGTH) && /^-?[\d.]+\s*[a-z]+$/i.test(value)) {
    return ` Pass a number of density-independent pixels instead: ${key}: ${parseFloat(value)}.`;
  }
  if (typeof value === 'string' && kind === NUMBER && LENGTH_STRING.test(value)) {
    return ` Pass the number itself: ${key}: ${parseFloat(value)}.`;
  }
  if (kind === COLOR) {
    return " Use a named color, '#rgb', '#rrggbb', '#rrggbbaa', 'rgb()', 'rgba()', 'hsl()', 'hwb()' or PlatformColor().";
  }
  return '';
}

function distance(a, b) {
  if (Math.abs(a.length - b.length) > 2) {
    return 3;
  }
  const row = new Array(b.length + 1);
  for (let j = 0; j <= b.length; j++) {
    row[j] = j;
  }
  for (let i = 1; i <= a.length; i++) {
    let previous = row[0];
    row[0] = i;
    for (let j = 1; j <= b.length; j++) {
      const current = row[j];
      row[j] = Math.min(row[j] + 1, row[j - 1] + 1, previous + (a[i - 1] === b[j - 1] ? 0 : 1));
      previous = current;
    }
  }
  return row[b.length];
}

/** The known style key closest to `key` (case-insensitive match first, then up to 2 edits), or null. */
function suggestion(key) {
  load();
  const lower = key.toLowerCase();
  let best = null;
  let bestDistance = 3;
  for (const known in StyleAttributes) {
    if (known.toLowerCase() === lower) {
      return known;
    }
    const d = distance(key, known);
    if (d < bestDistance) {
      best = known;
      bestDistance = d;
    }
  }
  return best;
}

function takes(valid, key) {
  return valid != null && (valid[key] !== undefined || (valid.style != null && valid.style[key] !== undefined));
}

function report(id, message, fiber) {
  if (reported.has(id)) {
    return;
  }
  reported.add(id);
  console.error(message + jsxSite(fiber));
}

/**
 * Checks `style` of a host view of type `type` (Loom's type: `name`, `valid` attributes) that `fiber` rendered:
 * values native would drop, and keys no view takes.
 */
/** Opt-in: the `propCheck` setting (`Loom.propCheck = true`, or the native config key). */
function enabled() {
  const ui = global.nativeFabricUIManager;
  const settings = ui != null ? ui.loomSettings : null;
  return settings != null && settings.propCheck === true;
}

function checkStyle(style, type, fiber) {
  if (style == null || !enabled()) {
    return;
  }
  load();
  const flat = flattenStyle(style);
  if (flat == null) {
    return;
  }
  const owner = nameOf(fiber != null && fiber._debugOwner != null ? fiber._debugOwner.type : null);
  const site = owner !== null ? `<${owner}>` : 'A component';
  const host = type.name;
  checkFlat(flat, type, fiber, site, owner, host, '');
  const when = flat.when;
  if (Array.isArray(when) && whenProblem(when) === null) {
    for (let i = 0; i < when.length; i++) {
      const nested = flattenStyle(when[i].style);
      if (nested != null) {
        checkFlat(nested, type, fiber, site, owner, host, `when[${i}].style.`);
      }
    }
  }
  for (const state of STATE_KEYS) {
    const value = flat[state];
    if (value != null && stateProblem(value) === null) {
      const nested = flattenStyle(value);
      if (nested != null) {
        checkFlat(nested, type, fiber, site, owner, host, `${state}.`);
      }
    }
  }
}

function checkFlat(flat, type, fiber, site, owner, host, path) {
  for (const key in flat) {
    const value = flat[key];
    const inState = path.charCodeAt(0) === 58; // ':'
    if (path !== '' && (key === 'when' || STATE_KEYS.includes(key) || (key === 'transition' && !inState))) {
      report(
        (owner || '') + '|' + host + '|' + path + key,
        `Loom: ${site} puts "${key}" inside "${path.slice(0, -1)}" on <${host}>. ` +
          `It only works at the top level of the style, so Loom ignores it there. Move it next to "${path.split('.')[0].replace(/\[\d+\]$/, '')}".` +
          (key === 'transition' ? ' (A "transition" inside a state such as ":pressed" is allowed: it times entering that state.)' : ''),
        fiber,
      );
      continue;
    }
    if (
      key !== 'transition' &&
      key !== 'when' &&
      !STATE_KEYS.includes(key) &&
      StyleAttributes[key] === undefined &&
      !takes(type.valid, key)
    ) {
      const near = suggestion(key);
      report(
        (owner || '') + '|' + host + '|?' + path + key,
        `Loom: ${site} passes an unknown style key "${path}${key}" to <${host}>. ` +
          'No view takes it, so native ignores it.' +
          (near !== null ? ` Did you mean "${near}"?` : ''),
        fiber,
      );
      continue;
    }
    const expected = problem(key, value);
    if (expected === null) {
      continue;
    }
    report(
      (owner || '') + '|' + host + '|' + path + key + '|' + describe(value),
      `Loom: ${site} passes style "${path}${key}": ${describe(value)} to <${host}>, which expects ${expected}. ` +
        (key === 'transition'
          ? "Loom uses the default for the invalid part (250 ms, 'ease', every property)."
          : key === 'when'
            ? 'Loom ignores the invalid entries (a value that is not an array: all of "when").'
            : STATE_KEYS.includes(key)
              ? `Loom ignores "${key}", so the view looks the same in that state.`
              : `Native ignores the value and keeps "${key}" at its default.`) +
        hint(key, value),
      fiber,
    );
  }
}

/** Reports once per component and name a prop or event the manifest decides Loom does not support. */
function checkUnsupported(props, type, fiber) {
  const entry = require('./LoomUnsupported')[type.name];
  if (entry === undefined) {
    return;
  }
  for (const kind of ['props', 'events']) {
    const table = entry[kind];
    if (table === undefined) {
      continue;
    }
    for (const key in table) {
      if (props[key] !== undefined) {
        report(
          'unsupported|' + type.name + '|' + key,
          `Loom: <${type.name}> ${kind === 'props' ? 'prop' : 'event'} "${key}" is not supported, so it has no effect` +
            (table[key] !== '' ? `: ${table[key]}.` : '.'),
          fiber,
        );
      }
    }
  }
}

module.exports = {checkStyle, checkUnsupported, problem, suggestion};
