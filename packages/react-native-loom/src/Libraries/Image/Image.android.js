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
import type {AbstractImageAndroid, ImageAndroid} from './ImageTypes.flow';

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
import NativeImageLoaderAndroid, {
  type ImageSize,
} from './NativeImageLoaderAndroid';
import resolveAssetSource from './resolveAssetSource';
import * as React from 'react';
import {use} from 'react';

export type ImageInstance = HostInstance;

let _requestId = 1;
function generateRequestId() {
  return _requestId++;
}

/**
 * Retrieve the width and height (in pixels) of an image prior to displaying it
 *
 * See https://reactnative.dev/docs/image#getsize
 */
function getSize(
  url: string,
  success?: (width: number, height: number) => void,
  failure?: (error: unknown) => void,
): void | Promise<ImageSize> {
  const promise = NativeImageLoaderAndroid.getSize(url);
  if (typeof success !== 'function') {
    return promise;
  }
  promise
    .then(sizes => success(sizes.width, sizes.height))
    .catch(
      failure ||
        function () {
          console.warn('Failed to get size for image: ' + url);
        },
    );
}

/**
 * Retrieve the width and height (in pixels) of an image prior to displaying it
 * with the ability to provide the headers for the request
 *
 * See https://reactnative.dev/docs/image#getsizewithheaders
 */
function getSizeWithHeaders(
  url: string,
  headers: {[string]: string, ...},
  success?: (width: number, height: number) => void,
  failure?: (error: unknown) => void,
): void | Promise<ImageSize> {
  const promise = NativeImageLoaderAndroid.getSizeWithHeaders(url, headers);
  if (typeof success !== 'function') {
    return promise;
  }
  promise
    .then(sizes => success(sizes.width, sizes.height))
    .catch(
      failure ||
        function () {
          console.warn('Failed to get size for image: ' + url);
        },
    );
}

function prefetchWithMetadata(
  url: string,
  queryRootName: string,
  rootTag?: ?RootTag,
  callback: ?(requestId: number) => void,
): Promise<boolean> {
  // TODO: T79192300 Log queryRootName and rootTag
  return prefetch(url, callback);
}

function prefetch(
  url: string,
  callback: ?(requestId: number) => void,
): Promise<boolean> {
  const requestId = generateRequestId();
  callback && callback(requestId);
  return NativeImageLoaderAndroid.prefetchImage(url, requestId);
}

function abortPrefetch(requestId: number): void {
  NativeImageLoaderAndroid.abortRequest(requestId);
}

/**
 * Perform cache interrogation.
 *
 * See https://reactnative.dev/docs/image#querycache
 */
async function queryCache(
  urls: Array<string>,
): Promise<{[string]: 'memory' | 'disk' | 'disk/memory', ...}> {
  return NativeImageLoaderAndroid.queryCache(urls);
}

const EMPTY_IMAGE_SOURCE = {
  uri: undefined,
  width: undefined,
  height: undefined,
  headers: undefined,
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
/** A static asset's sources (`source={require(...)}` alone): the same for every item that shows it. */
const assetSources: Map<number, any> = new Map();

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
  if (
    typeof source === 'number' &&
    src == null &&
    srcSet == null &&
    width == null &&
    height == null &&
    crossOrigin == null &&
    referrerPolicy == null
  ) {
    let sources = assetSources.get(source);
    if (sources === undefined) {
      // $FlowFixMe[incompatible-type]
      sources = getImageSourcesFromImageProps({source}) || EMPTY_IMAGE_SOURCE;
      assetSources.set(source, sources);
    }
    return sources;
  }
  const args = [source, src, srcSet, width, height, crossOrigin, referrerPolicy];
  if (lastSourceArgs !== null && args.every((value, i) => lastSourceArgs != null && value === lastSourceArgs[i])) {
    return lastSources;
  }
  lastSourceArgs = args;
  lastSources =
    // $FlowFixMe[incompatible-type]
    getImageSourcesFromImageProps({crossOrigin, referrerPolicy, src, srcSet, width, height, source}) || EMPTY_IMAGE_SOURCE;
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
  defaultSource: mixed,
  loadingIndicatorSource: mixed,
): any {
  if (children != null) {
    throw new Error(
      'The <Image> component cannot contain children. If you want to render content on top of the image, consider using the <ImageBackground> component or absolute positioning.',
    );
  }
  if (defaultSource != null && loadingIndicatorSource != null) {
    throw new Error(
      'The <Image> component cannot have defaultSource and loadingIndicatorSource at the same time. Please use either defaultSource or loadingIndicatorSource.',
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

/** The size the source gives the view (before `styles.base` and the app's style): one source's, else the props'. */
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
    return resolved.length === 1 ? resolved[0][axis] : undefined;
  }
  return resolved[axis] ?? (axis === 'width' ? width : height);
}

function sourceHeadersOf(
  source: mixed,
  src: mixed,
  srcSet: mixed,
  width: mixed,
  height: mixed,
  crossOrigin: mixed,
  referrerPolicy: mixed,
): mixed {
  const resolved = imageSourcesOf(source, src, srcSet, width, height, crossOrigin, referrerPolicy);
  const headers = Array.isArray(resolved) ? resolved[0].headers : resolved.headers;
  return headers != null ? headers : undefined;
}

function resizeModeOf(style: mixed, resizeMode: mixed): mixed {
  // $FlowFixMe[incompatible-type]
  const flattened = flattenStyle<ImageStyleProp>(style);
  return convertObjectFitToResizeMode(flattened?.objectFit) || resizeMode || flattened?.resizeMode || 'cover';
}

function assetUriOf(asset: mixed): ?string {
  // $FlowFixMe[incompatible-type]
  const resolved = resolveAssetSource(asset);
  return resolved != null && resolved.uri != null ? resolved.uri : undefined;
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

let BaseImage: AbstractImageAndroid = ({
  ref: forwardedRef,
  alt,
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
  importantForAccessibility,
  defaultSource,
  loadingIndicatorSource,
  children,
  source,
  src,
  style,
  crossOrigin,
  referrerPolicy,
  srcSet,
  onLoadStart,
  onLoad,
  onLoadEnd,
  onError,
  width,
  height,
  resizeMode,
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
      source={nativeSourcesOf(source, src, srcSet, width, height, crossOrigin, referrerPolicy, children, defaultSource, loadingIndicatorSource)}
      headers={sourceHeadersOf(source, src, srcSet, width, height, crossOrigin, referrerPolicy)}
      style={[
        {
          width: sourceSizeOf(source, src, srcSet, width, height, crossOrigin, referrerPolicy, 'width'),
          height: sourceSizeOf(source, src, srcSet, width, height, crossOrigin, referrerPolicy, 'height'),
        },
        styles.base,
        style,
      ]}
      resizeMode={resizeModeOf(style, resizeMode)}
      shouldNotifyLoadEvents={onLoadStart != null || onLoad != null || onLoadEnd != null || onError != null ? true : undefined}
      onLoadStart={onLoadStart}
      onLoad={onLoad}
      onLoadEnd={onLoadEnd}
      onError={onError}
      defaultSource={assetUriOf(defaultSource)}
      loadingIndicatorSrc={assetUriOf(loadingIndicatorSource)}
      accessibilityLabel={ariaLabel ?? accessibilityLabel ?? alt}
      accessibilityLabelledBy={ariaLabelledBy ?? accessibilityLabelledBy}
      accessible={alt != null ? true : accessible}
      accessibilityState={accessibilityStateOf(accessibilityState, ariaBusy, ariaChecked, ariaDisabled, ariaExpanded, ariaSelected)}
      importantForAccessibility={ariaHidden === true ? 'no-hide-descendants' : importantForAccessibility}
      internal_analyticTag={analyticTag !== null ? analyticTag : undefined}
    />
  );
};

let _BaseImage = BaseImage;

const imageComponentDecorator = unstable_getImageComponentDecorator();
if (imageComponentDecorator != null) {
  _BaseImage = imageComponentDecorator(_BaseImage);
}

// $FlowExpectedError[incompatible-type] Eventually we need to move these functions from statics of the component to exports in the module.
const Image: ImageAndroid = _BaseImage;

Image.displayName = 'Image';

/**
 * Retrieve the width and height (in pixels) of an image prior to displaying it
 *
 * See https://reactnative.dev/docs/image#getsize
 */
// $FlowFixMe[incompatible-use] This property isn't writable but we're actually defining it here for the first time.
Image.getSize = getSize;

/**
 * Retrieve the width and height (in pixels) of an image prior to displaying it
 * with the ability to provide the headers for the request
 *
 * See https://reactnative.dev/docs/image#getsizewithheaders
 */
// $FlowFixMe[incompatible-use] This property isn't writable but we're actually defining it here for the first time.
Image.getSizeWithHeaders = getSizeWithHeaders;

/**
 * Prefetches a remote image for later use by downloading it to the disk
 * cache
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
 * Abort prefetch request.
 *
 * See https://reactnative.dev/docs/image#abortprefetch
 */
// $FlowFixMe[incompatible-use] This property isn't writable but we're actually defining it here for the first time.
Image.abortPrefetch = abortPrefetch;

/**
 * Perform cache interrogation.
 *
 * See https://reactnative.dev/docs/image#querycache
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
