#import <React-RCTAppDelegate/RCTDefaultReactNativeFactoryDelegate.h>

@class RCTRootViewFactory;

@interface RNTesterFactoryDelegate : RCTDefaultReactNativeFactoryDelegate

@property (nonatomic, weak) RCTRootViewFactory *rootViewFactory;

/** The observer APIs are off by default in React Native. Call once the factory has set its own flags. */
+ (void)enableObservers;

@end
