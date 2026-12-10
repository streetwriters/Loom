/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTLoomViewDecoration.h"

static RCTLoomViewDecorator gDecorator;
static BOOL (*gIsActive)(void);
static void (*gLayersChanged)(void);

void RCTLoomSetViewDecorator(RCTLoomViewDecorator decorator, BOOL (*isActive)(void), void (*layersChanged)(void))
{
  gDecorator = [decorator copy];
  gIsActive = isActive;
  gLayersChanged = layersChanged;
}

BOOL RCTLoomViewDecoratorActive(void)
{
  return gDecorator != nil && (gIsActive == NULL || gIsActive());
}

RCTLoomViewDecorator RCTLoomViewDecoratorGet(void)
{
  return gDecorator;
}

void RCTLoomLayersChanged(void)
{
  if (gLayersChanged != NULL) {
    gLayersChanged();
  }
}
