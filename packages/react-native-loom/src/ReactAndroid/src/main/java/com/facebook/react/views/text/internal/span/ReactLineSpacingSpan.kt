package com.facebook.react.views.text.internal.span

/**
 * Carries a text's `lineSpacing` (pixels) to the layout, which adds it between lines through
 * `StaticLayout.Builder.setLineSpacing`. It does not change the font metrics itself: `StaticLayout` carries them from
 * one line to the next, so a span that added to them would add up.
 */
internal class ReactLineSpacingSpan(val spacing: Float) : ReactSpan
