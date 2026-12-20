/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// The enumerated style values the renderer reads, by type: LOOM_ENUM_VALUE(Type, Id, "text"). A prop of that type holds one
// of the type's strings; the renderer keeps its id (the order here, from 1) beside the props. Append only.
// The JS development check (LoomEnumValues.js) is generated from this file by scripts/gen-enums.js.
//
// LOOM_ENUM_PROP("prop", Type, "allowed"...) lists the values development accepts for a prop (a subset of its type's).

#ifdef LOOM_ENUM_VALUE

LOOM_ENUM_VALUE(Position, Relative, "relative")
LOOM_ENUM_VALUE(Position, Absolute, "absolute")
LOOM_ENUM_VALUE(Position, Static, "static")
LOOM_ENUM_VALUE(Position, Sticky, "sticky")

LOOM_ENUM_VALUE(Display, Flex, "flex")
LOOM_ENUM_VALUE(Display, None, "none")
LOOM_ENUM_VALUE(Display, Contents, "contents")

LOOM_ENUM_VALUE(FlexDirection, Column, "column")
LOOM_ENUM_VALUE(FlexDirection, Row, "row")
LOOM_ENUM_VALUE(FlexDirection, RowReverse, "row-reverse")
LOOM_ENUM_VALUE(FlexDirection, ColumnReverse, "column-reverse")

LOOM_ENUM_VALUE(FlexWrap, NoWrap, "nowrap")
LOOM_ENUM_VALUE(FlexWrap, Wrap, "wrap")
LOOM_ENUM_VALUE(FlexWrap, WrapReverse, "wrap-reverse")

LOOM_ENUM_VALUE(Justify, FlexStart, "flex-start")
LOOM_ENUM_VALUE(Justify, FlexEnd, "flex-end")
LOOM_ENUM_VALUE(Justify, Center, "center")
LOOM_ENUM_VALUE(Justify, SpaceBetween, "space-between")
LOOM_ENUM_VALUE(Justify, SpaceAround, "space-around")
LOOM_ENUM_VALUE(Justify, SpaceEvenly, "space-evenly")

LOOM_ENUM_VALUE(Align, Auto, "auto")
LOOM_ENUM_VALUE(Align, FlexStart, "flex-start")
LOOM_ENUM_VALUE(Align, FlexEnd, "flex-end")
LOOM_ENUM_VALUE(Align, Center, "center")
LOOM_ENUM_VALUE(Align, Stretch, "stretch")
LOOM_ENUM_VALUE(Align, Baseline, "baseline")
LOOM_ENUM_VALUE(Align, SpaceBetween, "space-between")
LOOM_ENUM_VALUE(Align, SpaceAround, "space-around")
LOOM_ENUM_VALUE(Align, SpaceEvenly, "space-evenly")

LOOM_ENUM_VALUE(Overflow, Visible, "visible")
LOOM_ENUM_VALUE(Overflow, Hidden, "hidden")
LOOM_ENUM_VALUE(Overflow, Scroll, "scroll")

LOOM_ENUM_VALUE(Direction, Ltr, "ltr")
LOOM_ENUM_VALUE(Direction, Rtl, "rtl")

LOOM_ENUM_VALUE(BoxSizing, BorderBox, "border-box")
LOOM_ENUM_VALUE(BoxSizing, ContentBox, "content-box")

#endif

#ifdef LOOM_ENUM_PROP

LOOM_ENUM_PROP("position", Position, "absolute", "relative", "static", "sticky")
LOOM_ENUM_PROP("display", Display, "flex", "none", "contents")
LOOM_ENUM_PROP("flexDirection", FlexDirection, "row", "column", "row-reverse", "column-reverse")
LOOM_ENUM_PROP("flexWrap", FlexWrap, "wrap", "nowrap", "wrap-reverse")
LOOM_ENUM_PROP("justifyContent", Justify, "flex-start", "flex-end", "center", "space-between", "space-around", "space-evenly")
LOOM_ENUM_PROP("alignItems", Align, "flex-start", "flex-end", "center", "stretch", "baseline")
LOOM_ENUM_PROP("alignSelf", Align, "auto", "flex-start", "flex-end", "center", "stretch", "baseline")
LOOM_ENUM_PROP("alignContent", Align, "flex-start", "flex-end", "center", "stretch", "space-between", "space-around", "space-evenly")
LOOM_ENUM_PROP("overflow", Overflow, "visible", "hidden", "scroll")

#endif
