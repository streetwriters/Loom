/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

// The Metal rasterizer of Loom's `paint` frames (see LoomPaint): decodes the float frame and draws it into any
// BGRA8 texture. Shared by the on-screen layers and the image export, so both render identically.

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

NS_ASSUME_NONNULL_BEGIN

struct RCTLoomPaintHeader {
  float bleedTop, bleedRight, bleedBottom, bleedLeft;
  size_t aboveStart;
  size_t total;
  /** The run of ops in each section that never changes while `programId` stays the same; empty at its section's start. */
  size_t belowRunStart, belowRunEnd;
  size_t aboveRunStart, aboveRunEnd;
  float programId;
};

/** Validates the frame header; false for a malformed or truncated frame. */
bool RCTLoomPaintReadHeader(const float *frame, size_t count, struct RCTLoomPaintHeader *header);

@interface RCTLoomPaintRenderer : NSObject

/** The renderer shared by every painted view, or nil without Metal. */
+ (nullable instancetype)shared;
@property (nonatomic, readonly) id<MTLDevice> device;
@property (nonatomic, readonly) id<MTLCommandQueue> queue;

/**
 * Encodes one section (0 below the children, 1 above) of a frame into `texture`, whose pixel size is the view plus
 * its bleed times `scale`. `clear` starts from transparent. Returns false for a malformed frame (nothing is drawn).
 */
- (BOOL)encodeFrame:(const float *)frame
              count:(size_t)count
            section:(int)section
              scale:(float)scale
              clear:(BOOL)clear
            texture:(id<MTLTexture>)texture
      commandBuffer:(id<MTLCommandBuffer>)commandBuffer;

/**
 * As above, drawing only `part` of the section: 0 all of it, 1 its constant run, 2 the ops before the run, 3 the ops
 * after it. Parts 2 and 3 go on top of what the texture holds (`clear:NO`).
 */
- (BOOL)encodeFrame:(const float *)frame
              count:(size_t)count
            section:(int)section
               part:(int)part
              scale:(float)scale
              clear:(BOOL)clear
            texture:(id<MTLTexture>)texture
      commandBuffer:(id<MTLCommandBuffer>)commandBuffer;

/** As above, drawn at `origin` (points from the texture's top left) instead of at its corner. */
- (BOOL)encodeFrame:(const float *)frame
              count:(size_t)count
            section:(int)section
               part:(int)part
             origin:(CGPoint)origin
              scale:(float)scale
              clear:(BOOL)clear
            texture:(id<MTLTexture>)texture
      commandBuffer:(id<MTLCommandBuffer>)commandBuffer;

/** Draws `source` (the same size, premultiplied) over `texture`. */
- (BOOL)compositeTexture:(id<MTLTexture>)source onto:(id<MTLTexture>)texture commandBuffer:(id<MTLCommandBuffer>)commandBuffer;

/** Compiles the shaders on a background queue so the first draw does not wait for them. */
- (void)prewarm;

/** Drops the cached path masks. */
- (void)trimCaches;

@end

NS_ASSUME_NONNULL_END
