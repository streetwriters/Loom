/**
 * Loom: which JS renderer this bundle runs, decided when the app is bundled. Loom's Metro integration resolves this
 * module to an empty one when the app chose React Native's own Fabric renderer (`withLoom(config, root, {jsRenderer:
 * 'fabric'})`), so `loom` is then undefined.
 */
'use strict';

module.exports = {loom: true};
