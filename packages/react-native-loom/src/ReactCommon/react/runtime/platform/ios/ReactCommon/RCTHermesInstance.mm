/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTHermesInstance.h"

#import <Foundation/Foundation.h>
#import <react/runtime/hermes/HermesInstance.h>

namespace facebook::react {

void LoomPrewarmHermesRuntime();
void LoomSetHermesInitialHeapSizeMB(uint32_t megabytes);

// Builds the default runtime on its own thread while dyld and UIKit start the app. The initial heap size is read
// here, not with the other settings, because the runtime is built before they are: `initialHermesHeapSize` in the
// Info.plist `Loom` dictionary, overridden by the `LoomInitialHermesHeapSize` user default.
__attribute__((constructor)) static void RCTLoomPrewarmHermesRuntime()
{
  @autoreleasepool {
    id configured = [NSUserDefaults.standardUserDefaults objectForKey:@"LoomInitialHermesHeapSize"];
    if (![configured respondsToSelector:@selector(intValue)]) {
      NSDictionary *loom = [NSBundle.mainBundle objectForInfoDictionaryKey:@"Loom"];
      configured = [loom isKindOfClass:NSDictionary.class] ? loom[@"initialHermesHeapSize"] : nil;
    }
    if ([configured respondsToSelector:@selector(intValue)] && [configured intValue] > 0) {
      LoomSetHermesInitialHeapSizeMB(static_cast<uint32_t>([configured intValue]));
    }
  }
  LoomPrewarmHermesRuntime();
}

std::unique_ptr<JSRuntime> RCTHermesInstance::createJSRuntime(
    std::shared_ptr<MessageQueueThread> msgQueueThread) noexcept
{
  return HermesInstance::createJSRuntime(
      _crashManagerProvider ? _crashManagerProvider() : nullptr, std::move(msgQueueThread), _allocInOldGenBeforeTTI);
}

} // namespace facebook::react
