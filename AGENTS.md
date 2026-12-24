# AGENTS.md

A change is one unit of work: a feature, a fix, a refactor. It can span several commits.

## Commits

- One-line Conventional Commits subject. Add a brief body only when the subject is not enough.
- No attribution lines (`Co-Authored-By` or similar).
- Commit on `main` as each change is verified; push only when asked.
- Commit the source of `apps/loom-bench-app`; never commit temporary files, scratch experiments, build output or bench results.

## Every change

- Update the docs in `website/` when behaviour, APIs or setup change.
- Find the simplest solution, and verify it before calling it done: Android on the emulator, iOS on the simulator.
- Bugs: first state what the user sees and which layer produces the wrong value. Then reason from the source to the cause before adding logs or rebuilding, and fix it where it starts, not where it shows.
- Loom must stay faster than Fabric: no performance regression for parity, simplicity or size.

## Overrides

- Loom is a package of hash-tracked overrides applied to the unmodified `react-native` from npm; see [Overrides model](website/architecture/overrides.md).
- A new file under `packages/react-native-loom/src/` must be listed in `overrides.json`.
- To try JS changes in an app, run `npx loom materialize --force` in it, and restart Metro with `--reset-cache` when needed.
- Libraries must work unchanged: emulate Fabric's contracts, and pay any cost only when a feature is used.
- New features are opt-in. React Native type additions go only in `react-native-loom/props`.

## Versions

- `0.<react-native minor>.<patch>[-rc.N]`: the minor matches the react-native minor it is locked to; patches are Loom's own.

## Code

- Few comments, technical only. No references to plans, tickets or history.
- No unnecessary tests, and none for project files such as CI or scripts. Use temporary test files while implementing, and never commit or push them.
- Run jest from `packages/react-native-loom`, not the repo root.
- Build outputs go on `/Volumes/Data`.

## Docs

- `website/` is the docs of the unreleased Loom ("next"). `website/versions.json` holds each release's values (React Native minor, upstream version, React version, Expo SDK or null) and which one is the latest (served at the site root); pages use `@@rn@@`, `@@react@@`, `@@expo@@` and the other tokens, and Expo-only text sits between `<!--expo-->` and `<!--/expo-->`, so one page serves every version.
- `website/versioned/<version>/` holds only the pages that differ from `website/`. Before changing a page in `website/` in a way that does not apply to a released version, run `node scripts/freeze-page.mjs <page> <versions...>` in `website/`; a fix to released behaviour is made in `website/` and in any frozen copy. A release is added with `node scripts/add-version.mjs`, which copies nothing. `npm run build` in `website/` builds every version.
- No tables for props, options or settings: one heading each.
- Say Loom tracks upstream and supports React Native 0.87+; don't pin docs to one release.
