/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTLoomViewLookup.h"

static RCTLoomViewForTag RCTLoomViewLookup;

void RCTLoomSetViewLookup(RCTLoomViewForTag lookup)
{
  RCTLoomViewLookup = [lookup copy];
}

UIView *RCTLoomViewWithTag(NSInteger tag)
{
  return RCTLoomViewLookup != nil ? RCTLoomViewLookup(tag) : nil;
}
