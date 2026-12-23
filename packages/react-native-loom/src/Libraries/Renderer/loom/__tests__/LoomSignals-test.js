/**
 * The signal core: notification, batching, laziness and disposal.
 */
'use strict';

const {signal, computed, effect, batch, untracked, isSignal} = require('../LoomSignals');

describe('Loom signals', () => {
  it('runs an effect once for a diamond of computed values', () => {
    const a = signal(1);
    const b = computed(() => a.value * 2);
    const c = computed(() => a.value + 1);
    const d = computed(() => b.value + c.value);
    let runs = 0;
    let seen = null;
    const dispose = effect(() => {
      runs++;
      seen = d.value;
    });
    expect(runs).toBe(1);
    expect(seen).toBe(4);
    a.value = 2;
    expect(runs).toBe(2);
    expect(seen).toBe(7); // b=4, c=3
    dispose();
  });

  it('notifies once per batch', () => {
    const a = signal(0);
    let runs = 0;
    const dispose = effect(() => {
      a.value;
      runs++;
    });
    expect(runs).toBe(1);
    const returned = batch(() => {
      a.value = 1;
      a.value = 2;
      return 'done';
    });
    expect(returned).toBe('done');
    expect(runs).toBe(2);
    dispose();
  });

  it('computes lazily and caches until a dependency changes', () => {
    const a = signal(1);
    let calls = 0;
    const doubled = computed(() => {
      calls++;
      return a.value * 2;
    });
    expect(calls).toBe(0);
    expect(doubled.peek()).toBe(2);
    expect(calls).toBe(1);
    expect(doubled.peek()).toBe(2);
    expect(calls).toBe(1);
    a.value = 2;
    expect(calls).toBe(1);
    expect(doubled.peek()).toBe(4);
    expect(calls).toBe(2);
  });

  it('stops notifying after dispose', () => {
    const a = signal(0);
    let runs = 0;
    const dispose = effect(() => {
      a.value;
      runs++;
    });
    a.value = 1;
    expect(runs).toBe(2);
    dispose();
    a.value = 2;
    expect(runs).toBe(2);
    expect(a.peek()).toBe(2);
  });

  it('runs the previous cleanup before the next run and on dispose', () => {
    const a = signal(0);
    const log = [];
    const dispose = effect(() => {
      const value = a.value;
      log.push('run ' + value);
      return () => log.push('cleanup ' + value);
    });
    a.value = 1;
    expect(log).toEqual(['run 0', 'cleanup 0', 'run 1']);
    dispose();
    expect(log).toEqual(['run 0', 'cleanup 0', 'run 1', 'cleanup 1']);
  });

  it('treats an equal write as a no-op', () => {
    const a = signal(1);
    let runs = 0;
    const dispose = effect(() => {
      a.value;
      runs++;
    });
    a.value = 1;
    expect(runs).toBe(1);
    a.value = 2;
    expect(runs).toBe(2);
    dispose();
  });

  it('does not track reads inside untracked', () => {
    const a = signal(0);
    let runs = 0;
    const dispose = effect(() => {
      untracked(() => a.value);
      runs++;
    });
    a.value = 1;
    expect(runs).toBe(1);
    dispose();
  });

  it('subscribes without the initial call and unsubscribes', () => {
    const a = signal(0);
    const seen = [];
    const unsubscribe = a.subscribe(value => seen.push(value));
    expect(seen).toEqual([]);
    a.value = 1;
    a.value = 2;
    expect(seen).toEqual([1, 2]);
    unsubscribe();
    a.value = 3;
    expect(seen).toEqual([1, 2]);
  });

  it('is written as its value by JSON.stringify', () => {
    const a = signal(2);
    expect(JSON.stringify({a, b: computed(() => a.value * 2)})).toBe('{"a":2,"b":4}');
  });

  it('has no implicit conversion: a signal used as a primitive throws in development', () => {
    const a = signal(5);
    const derived = computed(() => a.value + 1);
    expect(() => `${a}`).toThrow(/primitive/);
    expect(() => a > 3).toThrow(/Read `\.value`/);
    expect(() => derived + 1).toThrow(/primitive/);
    expect(a.value).toBe(5);
    expect(a.valueOf).toBe(Object.prototype.valueOf);
    expect(isSignal(a)).toBe(true);
    expect(isSignal({})).toBe(false);
    expect(isSignal(null)).toBe(false);
  });

  it('names a signal from its option or, in development, its call site', () => {
    expect(signal(0, {name: 'count'}).name).toBe('count');
    expect(computed(() => 1, {name: 'one'}).name).toBe('one');
    expect(signal(0).name).toMatch(/LoomSignals-test/);
  });

  it('runs the other effects of a pass when one throws, and keeps it subscribed', () => {
    const a = signal(0);
    let explode = false;
    let good = 0;
    const disposeBad = effect(() => {
      a.value;
      if (explode) {
        throw new Error('boom');
      }
    });
    const disposeGood = effect(() => {
      a.value;
      good++;
    });
    expect(good).toBe(1);
    explode = true;
    expect(() => {
      a.value = 1;
    }).toThrow('boom');
    // The sibling in the same pass still ran.
    expect(good).toBe(2);
    // And the throwing effect is still subscribed (it was not stranded DIRTY).
    expect(() => {
      a.value = 2;
    }).toThrow('boom');
    expect(good).toBe(3);
    explode = false;
    a.value = 3;
    expect(good).toBe(4);
    disposeBad();
    disposeGood();
  });

  it('runs many independent subscribers in one pass without calling it a loop', () => {
    const shared = signal(0);
    const seen = [];
    const disposers = [];
    for (let i = 0; i < 200; i++) {
      disposers.push(shared.subscribe(value => seen.push(value)));
    }
    shared.value = 1;
    expect(seen.length).toBe(200);
    for (const dispose of disposers) {
      dispose();
    }
  });

  it('throws instead of looping forever when an effect writes its own source', () => {
    const a = signal(0);
    expect(() =>
      effect(() => {
        a.value = a.value + 1;
      }),
    ).toThrow(/effect loop/);
  });

  it('names the signals an effect loop keeps writing', () => {
    const ticker = signal(0, {name: 'ticker'});
    expect(() =>
      effect(() => {
        ticker.value = ticker.value + 1;
      }),
    ).toThrow(/written by effects: ticker/);
  });
});

describe('derive and read (what react-native-loom/babel compiles a JSX read into)', () => {
  const {derive, read, observerCount, subscribeBound} = require('../LoomSignals');

  it('an expression that read a signal is a computed value, one that read none is its plain value', () => {
    const count = signal(2);
    const bound = derive(() => count.value * 2);
    expect(isSignal(bound)).toBe(true);
    expect(bound.peek()).toBe(4);
    count.value = 5;
    expect(bound.peek()).toBe(10);
    const plain = {value: 7};
    expect(derive(() => plain.value + 1)).toBe(8); // not a signal: exactly what the JSX would have passed
  });

  it('a derived value is linked to its sources only while something binds it', () => {
    const count = signal(1);
    const bound = derive(() => count.value + 1);
    expect(observerCount(count)).toBe(0); // a render that is thrown away leaves nothing behind
    const seen = [];
    const dispose = subscribeBound(bound, value => seen.push(value));
    expect(observerCount(count)).toBe(1);
    count.value = 2;
    expect(seen).toEqual([3]);
    dispose();
    expect(observerCount(count)).toBe(0);
    count.value = 3;
    expect(seen).toEqual([3]);
  });

  it('rethrows what the expression throws, as the JSX would have', () => {
    const count = signal(1);
    expect(() => derive(() => {
      void count.value;
      throw new Error('boom');
    })).toThrow('boom');
  });

  it('read is the signal itself, or the plain .value of anything else', () => {
    const count = signal(1);
    expect(read(count)).toBe(count);
    expect(read({value: 'x'})).toBe('x');
  });
});

describe('Loom signals in production', () => {
  it('converts to a constant instead of throwing, with no lookup', () => {
    const previous = global.__DEV__;
    global.__DEV__ = false;
    try {
      jest.isolateModules(() => {
        const prod = require('../LoomSignals');
        const a = prod.signal(5);
        expect(`${a}`).toBe('');
        expect(+a).toBeNaN();
        expect(a.name).toBeUndefined();
        expect(prod.read(a)).toBe(a);
      });
    } finally {
      global.__DEV__ = previous;
    }
  });
});

describe('default names from a bundle URL', () => {
  it('names a signal by its function and bundle line, not the whole URL', () => {
    const real = Error;
    const stack = [
      'Error',
      '    at callSite (http://localhost:8081/index.bundle//&platform=android&dev=true:10:5)',
      '    at CounterCard (http://localhost:8081/index.bundle//&platform=android&dev=true:287990:93)',
    ].join('\n');
    global.Error = function FakeError() {
      return {stack};
    };
    try {
      expect(signal(1).name).toBe('CounterCard:287990');
    } finally {
      global.Error = real;
    }
  });
});
