#import <CoreMotion/CoreMotion.h>
#import <Foundation/Foundation.h>

#if LOOM_RENDERER

#import <react/renderer/loom/motion/LoomMotion.h>

using namespace facebook::react;

/** The sensors of `loom.motion`: gravity direction (g), rotation rate (rad/s) and a shake impulse. */
@interface RCTLoomMotion : NSObject
@end

@implementation RCTLoomMotion

+ (void)load
{
  loom_motion::registerModule();
  loom_motion::setSensors([](bool on) { [RCTLoomMotion run:on]; });
}

+ (void)run:(BOOL)on
{
  static CMMotionManager *manager;
  static NSOperationQueue *queue;
  if (!on) {
    [manager stopDeviceMotionUpdates];
    return;
  }
  if (manager == nil) {
    manager = [CMMotionManager new];
    queue = [NSOperationQueue new];
    queue.name = @"LoomMotion";
    queue.maxConcurrentOperationCount = 1;
  }
  if (!manager.deviceMotionAvailable || manager.deviceMotionActive) {
    return;
  }
  manager.deviceMotionUpdateInterval = 1.0 / 60.0;
  __block double shake = 0;
  [manager startDeviceMotionUpdatesToQueue:queue
                               withHandler:^(CMDeviceMotion *motion, NSError *error) {
                                 if (motion == nil) {
                                   return;
                                 }
                                 // A hard move rises at once and falls back over a fraction of a second.
                                 const CMAcceleration a = motion.userAcceleration;
                                 const double magnitude = sqrt(a.x * a.x + a.y * a.y + a.z * a.z) * 9.80665;
                                 shake = MAX(shake * 0.94, magnitude / 12.0);
                                 loom_motion::publish(
                                     loom_motion::kGravityX,
                                     {motion.gravity.x,
                                      motion.gravity.y,
                                      motion.gravity.z,
                                      motion.rotationRate.x,
                                      motion.rotationRate.y,
                                      motion.rotationRate.z,
                                      shake});
                               }];
}

@end

#endif // LOOM_RENDERER
