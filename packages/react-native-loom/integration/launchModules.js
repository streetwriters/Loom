/**
 * Loom: a Metro polyfill (it runs after Metro's `require` polyfill and before the bundle's modules are defined).
 *
 * With lazy imports, a data module (a JSON file) is evaluated where the first render first reads it, so building its
 * objects is part of the render, while the JS thread sat idle before it waiting for the surface to start. This
 * records the data modules that took time to evaluate before the first commit (modules without dependencies whose
 * exports are plain data), saves their ids in Loom's store for this bundle, and on the next launch evaluates them as
 * idle-priority tasks once the bundle has run, so the render finds them evaluated; a surface start that arrives first
 * runs first. The ids are used only while the module graph (each module's id and dependency count) is the same, and
 * only for modules this bundle defines without dependencies.
 */
'use strict';

if (!__DEV__) {
  const ui = global.nativeFabricUIManager;
  const scheduler = global.nativeRuntimeScheduler;
  const define = global.__d;
  if (
    ui != null &&
    typeof ui.loomLaunchModules === 'function' &&
    scheduler != null &&
    typeof scheduler.unstable_scheduleCallback === 'function' &&
    typeof define === 'function'
  ) {
    const MIN_MS = 2;
    const IDLE_PRIORITY = 5;
    let recorded = [];
    let graph = 0x811c9dc5;
    const leaves = new Set();
    const isData = exports => {
      if (exports === null || typeof exports !== 'object') {
        return typeof exports !== 'function';
      }
      if (Object.getPrototypeOf(exports) !== Object.prototype && !Array.isArray(exports)) {
        return false;
      }
      const keys = Object.keys(exports);
      for (let i = 0; i < keys.length && i < 64; i++) {
        if (typeof exports[keys[i]] === 'function') {
          return false;
        }
      }
      return true;
    };

    // Called once per module (thousands at bundle start): a direct call with named parameters, no `arguments`.
    global.__d = function (factory, moduleId, dependencyMap) {
      if (typeof moduleId !== 'number') {
        return define(factory, moduleId, dependencyMap);
      }
      const count = dependencyMap == null ? 0 : dependencyMap.length;
      graph = Math.imul(Math.imul(graph ^ moduleId, 0x01000193) ^ count, 0x01000193) >>> 0;
      if (count !== 0) {
        return define(factory, moduleId, dependencyMap);
      }
      leaves.add(moduleId);
      return define(
        function (_global, _require, _importDefault, _importAll, module, exports, map) {
          if (recorded === null) {
            return factory.call(this, _global, _require, _importDefault, _importAll, module, exports, map);
          }
          const start = Date.now();
          const result = factory.call(this, _global, _require, _importDefault, _importAll, module, exports, map);
          if (recorded !== null && Date.now() - start >= MIN_MS && isData(module.exports)) {
            recorded.push(moduleId);
          }
          return result;
        },
        moduleId,
        dependencyMap,
      );
    };

    let saved = '';
    try {
      saved = ui.loomLaunchModules();
    } catch (error) {
      saved = '';
    }

    // Loom's renderer calls this after the first commit: what was recorded is saved for the next launch.
    global.__loomLaunchCommitted = () => {
      if (recorded === null) {
        return;
      }
      const list = graph + ':' + recorded.join(',');
      recorded = null;
      if (list !== saved) {
        try {
          ui.loomSetLaunchModules(list);
        } catch (error) {
          // no store: nothing is evaluated ahead next time
        }
      }
    };

    const colon = saved.indexOf(':');
    if (colon > 0) {
      // Scheduled now, they run after the bundle (the current task), when the graph is complete.
      scheduler.unstable_scheduleCallback(IDLE_PRIORITY, () => {
        if (saved.slice(0, colon) !== String(graph)) {
          return;
        }
        for (const id of saved.slice(colon + 1).split(',')) {
          const moduleId = Number(id);
          if (id !== '' && leaves.has(moduleId)) {
            scheduler.unstable_scheduleCallback(IDLE_PRIORITY, () => {
              global.__r(moduleId);
            });
          }
        }
      });
    }
  }
}
