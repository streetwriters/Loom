// Loom's dev checks (a list cell referencing a tag no commit created) also run in the Release builds the sweeps use.
global.__LOOM_CHECKS__ = true;
// Installs a minimal DevTools hook before any renderer loads, so the probe can walk committed fibers under
// either renderer. Must be imported first.
const roots = new Set();
if (globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ == null) {
  globalThis.__REACT_DEVTOOLS_GLOBAL_HOOK__ = {
    supportsFiber: true,
    renderers: new Map(),
    inject(renderer) {
      const id = this.renderers.size + 1;
      this.renderers.set(id, renderer);
      return id;
    },
    onCommitFiberRoot(id, root) {
      roots.add(root);
      globalThis.__probeOnCommit?.(root);
    },
    onCommitFiberUnmount() {},
    onPostCommitFiberRoot() {},
    checkDCE() {},
    onScheduleFiberRoot() {},
    setStrictMode() {},
    getInternalModuleRanges() {
      return [];
    },
    rendererInterfaces: new Map(),
    backends: new Map(),
    listeners: {},
    on() {},
    off() {},
    sub() {
      return () => {};
    },
    emit() {},
    isDisabled: false,
  };
}
export const fiberRoots = roots;
