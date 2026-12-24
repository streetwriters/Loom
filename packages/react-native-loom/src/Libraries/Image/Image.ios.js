/**
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 *
 * @flow strict-local
 * @format
 */

import type {HostInstance} from '../../src/private/types/HostInstance';
import type {ImageStyleProp} from '../StyleSheet/StyleSheet';
import type {RootTag} from '../Types/RootTagTypes';
import type {ImageProps} from './ImageProps';
import type {AbstractImageIOS, ImageIOS} from './ImageTypes.flow';
import type {ImageSize} from './NativeImageLoaderAndroid';

import {createRootTag} from '../ReactNative/RootTag';
import flattenStyle from '../StyleSheet/flattenStyle';
import StyleSheet from '../StyleSheet/StyleSheet';
import ImageAnalyticsTagContext from './ImageAnalyticsTagContext';
import {
  unstable_getImageComponentDecorator,
  useWrapRefWithImageAttachedCallbacks,
} from './ImageInjection';
import {getImageSourcesFromImageProps} from './ImageSourceUtils';
import {convertObjectFitToResizeMode} from './ImageUtils';
import ImageViewNativeComponent from './ImageViewNativeComponent';
import NativeImageLoaderIOS from './NativeImageLoaderIOS';
import resolveAssetSource from './resolveAssetSource';
import * as React from 'react';
import {use} from 'react';

export type ImageInstance = HostInstance;

function getSize(
  uri: string,
  success?: (width: number, height: number) => void,
  failure?: (error: unknown) => void,
): void | Promise<ImageSize> {
  const promise = NativeImageLoaderIOS.getSize(uri).then(([width, height]) => ({
    width,
    height,
  }));
  if (typeof success !== 'function') {
    return promise;
  }
  promise
    .then(sizes => success(sizes.width, sizes.height))
    .catch(
      failure ||
        function () {
          console.warn('Failed to get size for image: ' + uri);
        },
    );
}

function getSizeWithHeaders(
  uri: string,
  headers: {[string]: string, ...},
  success?: (width: number, height: number) => void,
  failure?: (error: unknown) => void,
): void | Promise<ImageSize> {
  const promise = NativeImageLoaderIOS.getSizeWithHeaders(uri, headers);
  if (typeof success !== 'function') {
    return promise;
  }
  promise
    .then(sizes => success(sizes.width, sizes.height))
    .catch(
      failure ||
        function () {
          console.warn('Failed to get size for image: ' + uri);
        },
    );
}

function prefetchWithMetadata(
  url: string,
  queryRootName: string,
  rootTag?: ?RootTag,
): Promise<boolean> {
  if (NativeImageLoaderIOS.prefetchImageWithMetadata) {
    // number params like rootTag cannot be nullable before TurboModules is available
    return NativeImageLoaderIOS.prefetchImageWithMetadata(
      url,
      queryRootName,
      // NOTE: RootTag type
      rootTag != null ? rootTag : createRootTag(0),
    );
  } else {
    return NativeImageLoaderIOS.prefetchImage(url);
  }
}

function prefetch(url: string): Promise<boolean> {
  return NativeImageLoaderIOS.prefetchImage(url);
}

async function queryCache(
  urls: Array<string>,
): Promise<{[string]: 'memory' | 'disk' | 'disk/memory', ...}> {
  return NativeImageLoaderIOS.queryCache(urls);
}

const EMPTY_IMAGE_SOURCE = {
  uri: undefined,
  width: undefined,
  height: undefined,
};

/**
 * A React component for displaying different types of images,
 * including network images, static resources, temporary local images, and
 * images from local disk, such as the camera roll.
 *
 * See https://reactnative.dev/docs/image
 */
// Loom: the native view's props are expressions of the props, not statements that build them, so a LoomList cell binds
// them natively (the compiler's bindings): per item, JS only calls the small resolvers below. What the native view gets
// is what upstream computes.

let lastSourceArgs: ?Array<mixed> = null;
let lastSources: any = null;

/** `getImageSourcesFromImageProps`, remembered for the last arguments (the props below all read it). */
function imageSourcesOf(
  source: mixed,
  src: mixed,
  srcSet: mixed,
  width: mixed,
  height: mixed,
  crossOrigin: mixed,
  referrerPolicy: mixed,
): any {
  const args = [source, src, srcSet, width, height, crossOrigin, referrerPolicy];
  if (lastSourceArgs !== null && args.every((value, i) => lastSourceArgs != null && value === lastSourceArgs[i])) {
    return lastSources;
  }
  lastSourceArgs = args;
  lastSources =
    // $FlowFixMe[incompatible-type]
    getImageSourcesFromImageProps({crossOrigin, height, referrerPolicy, source, src, srcSet, width}) || EMPTY_IMAGE_SOURCE;
  return lastSources;
}

function nativeSourcesOf(
  source: mixed,
  src: mixed,
  srcSet: mixed,
  width: mixed,
  height: mixed,
  crossOrigin: mixed,
  referrerPolicy: mixed,
  children: mixed,
): any {
  if (children != null) {
    throw new Error(
      'The <Image> component cannot contain children. If you want to render content on top of the image, consider using the <ImageBackground> component or absolute positioning.',
    );
  }
  const resolved = imageSourcesOf(source, src, srcSet, width, height, crossOrigin, referrerPolicy);
  if (Array.isArray(resolved)) {
    return resolved;
  }
  if (resolved.uri === '') {
    console.warn('source.uri should not be an empty string');
  }
  return [resolved];
}

/** The size one source gives the view (before `styles.base` and the app's style); none for a source set. */
function sourceSizeOf(
  source: mixed,
  src: mixed,
  srcSet: mixed,
  width: mixed,
  height: mixed,
  crossOrigin: mixed,
  referrerPolicy: mixed,
  axis: 'width' | 'height',
): mixed {
  const resolved = imageSourcesOf(source, src, srcSet, width, height, crossOrigin, referrerPolicy);
  if (Array.isArray(resolved)) {
    return undefined;
  }
  return resolved[axis] ?? (axis === 'width' ? width : height);
}

function resizeModeOf(style: mixed, resizeMode: mixed): mixed {
  // $FlowFixMe[incompatible-type]
  const flattened = flattenStyle<ImageStyleProp>(style);
  return convertObjectFitToResizeMode(flattened?.objectFit) || resizeMode || flattened?.resizeMode || 'cover';
}

function tintColorOf(style: mixed, tintColor: mixed): mixed {
  // $FlowFixMe[incompatible-type]
  return tintColor ?? flattenStyle<ImageStyleProp>(style)?.tintColor;
}

function accessibilityStateOf(state: any, busy: mixed, checked: mixed, disabled: mixed, expanded: mixed, selected: mixed): mixed {
  if (state == null && busy == null && checked == null && disabled == null && expanded == null && selected == null) {
    return undefined;
  }
  return {
    busy: busy ?? state?.busy,
    checked: checked ?? state?.checked,
    disabled: disabled ?? state?.disabled,
    expanded: expanded ?? state?.expanded,
    selected: selected ?? state?.selected,
  };
}

let BaseImage: AbstractImageIOS = ({
  ref: forwardedRef,
  'aria-labelledby': ariaLabelledBy,
  accessibilityLabelledBy,
  'aria-busy': ariaBusy,
  'aria-checked': ariaChecked,
  'aria-disabled': ariaDisabled,
  'aria-expanded': ariaExpanded,
  'aria-hidden': ariaHidden,
  'aria-label': ariaLabel,
  'aria-selected': ariaSelected,
  accessibilityState,
  accessibilityLabel,
  accessible,
  alt,
  children,
  crossOrigin,
  height,
  referrerPolicy,
  resizeMode,
  source,
  src,
  srcSet,
  style,
  tintColor,
  width,
  ...restProps
}: {
  ref?: React.RefSetter<ImageInstance>,
  ...ImageProps,
}) => {
  const actualRef = useWrapRefWithImageAttachedCallbacks(forwardedRef);
  const analyticTag = use(ImageAnalyticsTagContext);
  return (
    <ImageViewNativeComponent
      {...restProps}
      ref={actualRef}
      source={nativeSourcesOf(source, src, srcSet, width, height, crossOrigin, referrerPolicy, children)}
      style={[
        {
          width: sourceSizeOf(source, src, srcSet, width, height, crossOrigin, referrerPolicy, 'width'),
          height: sourceSizeOf(source, src, srcSet, width, height, crossOrigin, referrerPolicy, 'height'),
        },
        styles.base,
        style,
      ]}
      resizeMode={resizeModeOf(style, resizeMode)}
      tintColor={tintColorOf(style, tintColor)}
      accessibilityLabel={ariaLabel ?? accessibilityLabel ?? alt}
      accessibilityLabelledBy={ariaLabelledBy ?? accessibilityLabelledBy}
      accessible={ariaHidden === true ? false : alt != null ? true : accessible}
      accessibilityState={accessibilityStateOf(accessibilityState, ariaBusy, ariaChecked, ariaDisabled, ariaExpanded, ariaSelected)}
      internal_analyticTag={analyticTag != null ? analyticTag : undefined}
    />
  );
};

const imageComponentDecorator = unstable_getImageComponentDecorator();
if (imageComponentDecorator != null) {
  BaseImage = imageComponentDecorator(BaseImage);
}

// $FlowExpectedError[incompatible-type] Eventually we need to move these functions from statics of the component to exports in the module.
const Image: ImageIOS = BaseImage;

Image.displayName = 'Image';

/**
 * Retrieve the width and height (in pixels) of an image prior to displaying it.
 *
 * See https://reactnative.dev/docs/image#getsize
 */
// $FlowFixMe[incompatible-use] This property isn't writable but we're actually defining it here for the first time.
Image.getSize = getSize;

/**
 * Retrieve the width and height (in pixels) of an image prior to displaying it
 * with the ability to provide the headers for the request.
 *
 * See https://reactnative.dev/docs/image#getsizewithheaders
 */
// $FlowFixMe[incompatible-use] This property isn't writable but we're actually defining it here for the first time.
Image.getSizeWithHeaders = getSizeWithHeaders;

/**
 * Prefetches a remote image for later use by downloading it to the disk
 * cache.
 *
 * See https://reactnative.dev/docs/image#prefetch
 */
// $FlowFixMe[incompatible-use] This property isn't writable but we're actually defining it here for the first time.
Image.prefetch = prefetch;

/**
 * Prefetches a remote image for later use by downloading it to the disk
 * cache, and adds metadata for queryRootName and rootTag.
 *
 * See https://reactnative.dev/docs/image#prefetch
 */
// $FlowFixMe[incompatible-use] This property isn't writable but we're actually defining it here for the first time.
Image.prefetchWithMetadata = prefetchWithMetadata;

/**
 * Performs cache interrogation.
 *
 *  See https://reactnative.dev/docs/image#querycache
 */
// $FlowFixMe[incompatible-use] This property isn't writable but we're actually defining it here for the first time.
Image.queryCache = queryCache;

/**
 * Resolves an asset reference into an object.
 *
 * See https://reactnative.dev/docs/image#resolveassetsource
 */
// $FlowFixMe[incompatible-use] This property isn't writable but we're actually defining it here for the first time.
Image.resolveAssetSource = resolveAssetSource;

const styles = StyleSheet.create({
  base: {
    overflow: 'hidden',
  },
});

export default Image;
