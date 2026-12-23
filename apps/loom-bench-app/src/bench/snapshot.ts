// First-screen snapshots for the bench's four TTI screens. The setting itself is native: iOS reads
// the `LoomSnapshot` launch argument / user default, Android the `debug.loom.snapshot` property; with
// it off `capture` is a no-op.
import {LoomSnapshot} from '@react-native-loom/startup';
import {launchConfig} from './probe';

const SNAPSHOT_ROUTES = new Set(['home', 'chats', 'notes', 'shop', 'longlist', 'longlist-center', 'll-feed', 'll-chat']);

/** Called once per screen, after its ready marks: captures the tree this launch rendered. */
export function captureSnapshot(routeKey: string) {
  // Bench-only (snapshot-check.sh): variant 2 deletes every stored snapshot instead of capturing.
  if (launchConfig.snapshotVariant === 2) {
    LoomSnapshot.clearAll();
    return;
  }
  // A snapshot is stored under the launch URL, so only the screen this launch was for may capture: another
  // screen mounted on the way (the restored tab) would be replayed, and mismatch, on the next launch of this URL.
  if (launchConfig.screen && launchConfig.screen !== routeKey) {
    return;
  }
  if (SNAPSHOT_ROUTES.has(routeKey)) {
    LoomSnapshot.capture(routeKey);
  }
}
