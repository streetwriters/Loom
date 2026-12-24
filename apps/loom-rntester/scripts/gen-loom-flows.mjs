#!/usr/bin/env node
// Writes loom-flows/loom/<module>.yml: for every example of a module, open its deep link, press each button the example
// exposes (a Btn/Button testID derived from the example's name) and assert its output ids are visible after each press.
// Usage: node scripts/gen-loom-flows.mjs   (re-run after a module changes; the output is checked in)
import fs from 'node:fs';
import path from 'node:path';
import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';

const app = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const require = createRequire(import.meta.url);
const modulesDir = path.join(app, 'loom/modules');
const outDir = path.join(app, 'loom-flows/loom');
fs.mkdirSync(outDir, {recursive: true});
const OUT = /^(value|out|status|outcome|layout|done|state|count|log|text|measured|mounted|renders)/;
// Harness suffixes: a `${id}-x` on a line with a Btn/Button is a control, on any other a read-only output.
function harnessIds(source) {
  const controls = new Set();
  const outs = new Set();
  for (const line of source.split('\n')) {
    for (const m of line.matchAll(/\$\{id\}-([a-z][a-z0-9-]*)(?![a-z0-9-]*\$\{)/g)) {
      (/\b(Btn|Button)\b/.test(line) ? controls : outs).add(m[1]);
    }
  }
  return {controls: [...controls], outs: [...outs]};
}
// Components with literal ids named after their first word(s): an example `edge-zero` gets the `edge-*` ids.
function literalIds(source, name) {
  const words = name.split('-');
  const prefixes = [words.slice(0, 2).join('-'), words[0]];
  const controls = new Set();
  const outs = new Set();
  for (const m of source.matchAll(/<(Btn|Button|Out|Text|T|Row)\s[^>]*?(?:id|testID)="([^"]+)"/g)) {
    const id = m[2];
    const prefix = prefixes.find(p => id === p || id.startsWith(`${p}-`));
    if (prefix === undefined) continue;
    (m[1] === 'Btn' || m[1] === 'Button' ? controls : outs).add(id);
  }
  return {controls: [...controls], outs: [...outs]};
}
// Assertions a generated flow cannot derive: the example's own pass condition.
const EXTRA = {
  'propsig': [
    '- extendedWaitUntil:', '    visible:', "      id: 'propsig-value'", "      text: '2'", '    timeout: 5000',
  ],
  'ctxsig': [
    '- extendedWaitUntil:', '    visible:', "      id: 'ctxsig-value'", "      text: '2'", '    timeout: 5000',
  ],
  'hooksig': [
    '- extendedWaitUntil:', '    visible:', "      id: 'hooksig-value'", "      text: '2'", '    timeout: 5000',
  ],
  'storepath': [
    '- extendedWaitUntil:', '    visible:', "      id: 'storepath-value'", "      text: 'Bob'", '    timeout: 5000',
  ],
  'stylearray': [
    '- extendedWaitUntil:', '    visible:', "      id: 'stylearray-value'", "      text: 'width 80'", '    timeout: 5000',
  ],
  'render-interrupted': [
    '- tapOn:', "    id: 'render-interrupted-restart'",
    '- extendedWaitUntil:', '    visible:', "      id: 'render-interrupted-discarded'", "      text: '[1-9][0-9]*'", '    timeout: 8000',
    '- assertVisible:', "    id: 'render-interrupted-unplaced'", "    text: '0'",
  ],
  'prop-expand-throws': [
    '- extendedWaitUntil:', '    visible:', "      id: 'prop-expand-throws-caught'", '    timeout: 8000',
  ],
  'prop-expand-throws-folded-host': [
    '- extendedWaitUntil:', '    visible:', "      id: 'prop-expand-throws-folded-host-caught'", '    timeout: 8000',
  ],
  'prop-expand-throws-update': [
    '- tapOn:', "    id: 'prop-expand-throws-update-toggle'",
    '- extendedWaitUntil:', '    visible:', "      id: 'prop-expand-throws-update-caught'", '    timeout: 8000',
  ],
  'missing-field-throws': [
    '- extendedWaitUntil:', '    visible:', "      id: 'missing-field-throws-caught'", '    timeout: 8000',
  ],
  'render-sibling-throws': [
    '- extendedWaitUntil:', '    visible:', "      id: 'render-sibling-throws-unplaced'", "      text: '0'", '    timeout: 8000',
    '- assertVisible:', "    id: 'render-sibling-throws-caught'",
  ],
};
const files = fs.readdirSync(modulesDir).filter(f => f.endsWith('.js') && !f.includes('.shared.'));
const names = JSON.parse(require('node:child_process').execFileSync('node', [path.join(app, 'scripts/loom-names.mjs')], {encoding: 'utf8'}));
for (const file of files) {
  const base = path.basename(file, '.js');
  const source = fs.readFileSync(path.join(modulesDir, file), 'utf8') + (fs.existsSync(path.join(modulesDir, `${base}.shared.js`)) ? fs.readFileSync(path.join(modulesDir, `${base}.shared.js`), 'utf8') : '');
  const entry = names.find(m => m.file === file);
  const shared = harnessIds(source);
  if (!entry) continue;
  const lines = ['appId: ${APP_ID}', '---', '- launchApp:', '    stopApp: true', "- extendedWaitUntil:", "    visible: 'Components'", '    timeout: 30000'];
  for (const name of entry.examples) {
    const esc = name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
    const lit = literalIds(source, name);
    // The component the example renders: its own literal ids, whatever its name.
    for (const m of (entry.sources[name] ?? '').matchAll(/\(([\w.]*?(?:Btn|Button)),\s*\{[^}]*?(?:id|testID):\s*"([^"]+)"/g)) lit.controls.push(m[2]);
    for (const m of (entry.sources[name] ?? '').matchAll(/\(([\w.]*?(?:Out|Text|T|Row)),\s*\{[^}]*?(?:id|testID):\s*"([^"]+)"/g)) lit.outs.push(m[2]);
    const ids = [...new Set([...source.matchAll(new RegExp(`${esc}-([a-z0-9-]+)`, 'g'))].map(m => m[1]))];
    // Strict: ids the example declares or its own source names. Optional: ids a shared harness may or may not render.
    const strictControls = (entry.controls[name] ?? []).map(id => `${name}-${id}`);
    const strictOuts = (entry.outs[name] ?? []).map(id => `${name}-${id}`);
    const named = ids.map(id => `${name}-${id}`);
    const controls = [...new Set([...strictControls, ...named.filter(id => !OUT.test(id.slice(name.length + 1)) && !/root$|target$|scroll$|item|list|input$/.test(id))])];
    const outs = [...new Set([...strictOuts, ...named.filter(id => OUT.test(id.slice(name.length + 1)))])];
    const optionalControls = [...shared.controls.map(id => `${name}-${id}`), ...lit.controls].filter(id => !controls.includes(id));
    const optionalOuts = [...shared.outs.map(id => `${name}-${id}`), ...lit.outs].filter(id => !outs.includes(id));
    const assertOuts = () => {
      for (const id of outs.slice(0, 4)) lines.push('- assertVisible:', `    id: '${id}'`);
      for (const id of optionalOuts.slice(0, 4)) lines.push('- assertVisible:', `    id: '${id}'`, '    optional: true');
    };
    lines.push(`- openLink: \${SCHEME}://example/${entry.moduleKey}/${name}`, '- runFlow: ../helpers/confirm-open.yml', '- waitForAnimationToEnd:', '    timeout: 2000', '- assertVisible:', `    id: 'loom-example-${entry.moduleKey}/${name}'`, '- assertNotVisible:', "    text: 'A set test cases for the Fabric Interop Layer.'");
    assertOuts();
    for (const id of controls.slice(0, 12)) {
      lines.push('- tapOn:', `    id: '${id}'`, '- waitForAnimationToEnd:', '    timeout: 1500');
      assertOuts();
    }
    lines.push(...(EXTRA[name] ?? []));
    for (const id of optionalControls.slice(0, 12)) {
      lines.push('- tapOn:', `    id: '${id}'`, '    optional: true', '- waitForAnimationToEnd:', '    timeout: 1500');
      assertOuts();
    }
  }
  fs.writeFileSync(path.join(outDir, `${base}.yml`), lines.join('\n') + '\n');
}
