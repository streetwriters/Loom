/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include <gtest/gtest.h>

#include <react/renderer/animationbackend/AnimatedPropsBuilder.h>
#include <react/renderer/animationbackend/LoomAnimatedProps.h>
#include <random>

#include <folly/json.h>
#include <react/renderer/components/view/conversions.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/core/RawValue.h>
#include <react/renderer/graphics/Color.h>
#include <react/renderer/loom/props/LoomProps.h>

namespace facebook::react {

TEST(LoomPropKeys, FixedIdsAndFlags) {
  EXPECT_EQ(LoomPropKeys::find("width"), LoomKey::Width);
  EXPECT_EQ(LoomPropKeys::find("opacity"), LoomKey::Opacity);
  EXPECT_EQ(LoomPropKeys::nameOf(LoomKey::Transform), "transform");
  EXPECT_TRUE(LoomPropKeys::has(LoomKey::Opacity, kLoomKeyAnimPaint));
  EXPECT_TRUE(LoomPropKeys::has(LoomKey::Opacity, kLoomKeyPaintLane));
  EXPECT_FALSE(LoomPropKeys::has(LoomKey::Width, kLoomKeyAnimPaint));
  EXPECT_TRUE(LoomPropKeys::has(LoomKey::Width, kLoomKeyYogaStyle));
  EXPECT_TRUE(LoomPropKeys::has(LoomKey::BorderTopWidth, kLoomKeyBorderWidth));
  EXPECT_FALSE(LoomPropKeys::has(LoomKey::Border, kLoomKeyBorderWidth));
  EXPECT_TRUE(LoomPropKeys::has(LoomKey::FontSize, kLoomKeyAnimText));
  EXPECT_TRUE(LoomPropKeys::has(LoomKey::BorderTopLeftRadius, kLoomKeyAnimPaint));
  EXPECT_TRUE(LoomPropKeys::has(LoomKey::BorderTopLeftRadius, kLoomKeyPaintWithoutView));
  EXPECT_TRUE(LoomPropKeys::has(LoomKey::ZIndex, kLoomKeyLayoutShape));
  EXPECT_FALSE(LoomPropKeys::has(LoomKey::ZIndex, kLoomKeyYogaStyle));
}

TEST(LoomPropKeys, DynamicKeysAreStable) {
  EXPECT_EQ(LoomPropKeys::find("someLibraryProp"), 0);
  const auto id = LoomPropKeys::idOf("someLibraryProp");
  EXPECT_GE(id, LoomKey::FixedCount);
  EXPECT_EQ(LoomPropKeys::idOf("someLibraryProp"), id);
  EXPECT_EQ(LoomPropKeys::find("someLibraryProp"), id);
  EXPECT_EQ(LoomPropKeys::nameOf(id), "someLibraryProp");
  // Flags follow the name, also for keys outside the fixed list.
  EXPECT_TRUE(LoomPropKeys::has(LoomPropKeys::idOf("shadowSomething"), kLoomKeyAnimPaint));
}

TEST(LoomValue, ScalarsAndSize) {
  static_assert(sizeof(LoomValue) <= 16);
  LoomValue number = 2.5;
  LoomValue integer = int64_t{3};
  LoomValue text = "abc";
  EXPECT_TRUE(number.isNumber());
  EXPECT_EQ(integer.asDouble(), 3.0);
  EXPECT_EQ(text.getString(), "abc");
  EXPECT_EQ(LoomValue(1.0), LoomValue(int64_t{1}));
  LoomValue copy = text;
  EXPECT_TRUE(copy.identical(text));
  LoomValue moved = std::move(copy);
  EXPECT_TRUE(copy.isNull());
  EXPECT_EQ(moved, text);
}

TEST(LoomValue, DynamicRoundTrip) {
  folly::dynamic value = folly::dynamic::object("a", 1.5)("b", folly::dynamic::array(1, "x", nullptr, true))(
      "c", folly::dynamic::object("d", false));
  const auto loom = LoomValue::fromDynamic(value);
  EXPECT_EQ(loom.toDynamic(), value);
  EXPECT_EQ(LoomValue::fromDynamic(value), loom);
}

TEST(LoomTransform, ParsesAndRoundTrips) {
  folly::dynamic transform = folly::dynamic::array(
      folly::dynamic::object("translateX", 10),
      folly::dynamic::object("translateY", "50%"),
      folly::dynamic::object("rotate", "45deg"),
      folly::dynamic::object("skewX", "0.5rad"),
      folly::dynamic::object("scale", 2),
      folly::dynamic::object("perspective", 500));
  const auto value = LoomValue::fromDynamic(transform, true);
  ASSERT_TRUE(value.isTransform());
  EXPECT_EQ(value.transform()->operations.size(), 6u);
  EXPECT_FALSE(value.transform()->isSimple2D());
  EXPECT_EQ(value.toDynamic(), LoomValue::fromDynamic(value.toDynamic(), true).toDynamic());
  EXPECT_EQ(value.toDynamic()[2]["rotate"], "45deg");
  EXPECT_EQ(value.toDynamic()[1]["translateY"], "50%");

  folly::dynamic matrix = folly::dynamic::array();
  for (int i = 0; i < 16; ++i) {
    matrix.push_back(i % 5 == 0 ? 1 : 0);
  }
  const auto withMatrix =
      LoomValue::fromDynamic(folly::dynamic::array(folly::dynamic::object("matrix", matrix)), true);
  ASSERT_TRUE(withMatrix.isTransform());
  EXPECT_EQ(withMatrix.toDynamic()[0]["matrix"].size(), 16u);

  const auto planar = LoomValue::fromDynamic(
      folly::dynamic::array(folly::dynamic::object("matrix", folly::dynamic::array(1, 2, 3, 4, 5, 6, 7, 8, 9))), true);
  ASSERT_TRUE(planar.isTransform());
  const auto widened = planar.toDynamic()[0]["matrix"];
  ASSERT_EQ(widened.size(), 16u);
  EXPECT_EQ(widened[3], 3);
  EXPECT_EQ(widened[5], 5);
  EXPECT_EQ(widened[10], 1);
  EXPECT_EQ(widened[12], 7);
  EXPECT_EQ(widened[15], 9);

  // Fabric drops a transform it rejects: a matrix beside other operations, or one of another size.
  for (const auto& invalid : {
           folly::dynamic::array(
               folly::dynamic::object("matrix", folly::dynamic::array(1, 2, 3, 4, 5, 6, 7, 8, 9)),
               folly::dynamic::object("scale", 2)),
           folly::dynamic::array(folly::dynamic::object("matrix", folly::dynamic::array(1, 2, 3, 4, 5, 6))),
           folly::dynamic::array(folly::dynamic::object("bogus", 1))}) {
    const auto dropped = LoomValue::fromDynamic(invalid, true);
    ASSERT_TRUE(dropped.isTransform());
    EXPECT_TRUE(dropped.transform()->operations.empty());
  }

  const auto simple = LoomValue::fromDynamic(
      folly::dynamic::array(folly::dynamic::object("translateX", 1), folly::dynamic::object("scale", 1)),
      true);
  EXPECT_TRUE(simple.transform()->isSimple2D());
  EXPECT_FALSE(simple.transform()->isIdentity());
  const auto identity = LoomValue::fromDynamic(
      folly::dynamic::array(folly::dynamic::object("translateX", 0), folly::dynamic::object("scale", 1)),
      true);
  EXPECT_TRUE(identity.transform()->isIdentity());

  // Forms a transform cannot give back exactly stay arrays.
  EXPECT_TRUE(LoomValue::fromDynamic(
                  folly::dynamic::array(folly::dynamic::object("rotate", "+45deg")), true)
                  .isArray());
  EXPECT_TRUE(LoomValue::fromDynamic(
                  folly::dynamic::array(folly::dynamic::object("translate", folly::dynamic::array(1, 2))), true)
                  .isArray());
}

// Loom keeps a transform exactly when Fabric's converter accepts it, and drops it as Fabric does when it does not.
TEST(LoomTransform, AgreesWithFabricsConverterOnRandomValues) {
  std::mt19937 random(7);
  const auto pick = [&](size_t count) { return random() % count; };
  const char* const names[] = {"matrix", "perspective", "rotateX", "rotate", "scale", "scaleX", "translateX", "translateY", "skewY", "bogus", "translate"};
  const auto number = [&]() -> folly::dynamic { return static_cast<double>(pick(9)) - 3; };
  const auto operand = [&]() -> folly::dynamic {
    switch (pick(7)) {
      case 0: return "45deg";
      case 1: return "50%";
      case 2: return "garbage";
      case 3: return nullptr;
      case 4: return true;
      default: return number();
    }
  };
  const ContextContainer contextContainer;
  const PropsParserContext context{-1, contextContainer};
  for (int round = 0; round < 4000; ++round) {
    folly::dynamic array = folly::dynamic::array();
    const auto count = pick(4);
    for (size_t i = 0; i < count; ++i) {
      const std::string name = names[pick(std::size(names))];
      folly::dynamic value;
      if (name == "matrix") {
        value = folly::dynamic::array();
        static const size_t sizes[] = {9, 16, 16, 6, 4, 0};
        const auto size = sizes[pick(std::size(sizes))];
        for (size_t element = 0; element < size; ++element) {
          value.push_back(pick(12) == 0 ? operand() : number());
        }
      } else {
        value = operand();
      }
      array.push_back(folly::dynamic::object(name, std::move(value)));
    }
    Transform fabric;
    try {
      fromRawValue(context, RawValue(array), fabric);
    } catch (const std::exception&) {
      fabric = {}; // convertRawProp logs the exception and keeps the default
    }
    const auto loom = LoomValue::fromDynamic(array, true);
    const bool fabricKeeps = !fabric.operations.empty();
    const bool loomKeeps = !loom.isTransform() || !loom.transform()->operations.empty();
    if (array.empty()) {
      continue;
    }
    // Translate lists and signed angles are forms Loom does not type; it keeps them for the platform.
    EXPECT_EQ(fabricKeeps, loomKeeps) << folly::toJson(array);
    if (fabricKeeps && loom.isTransform()) {
      EXPECT_EQ(loom.transform()->operations.size(), fabric.operations.size()) << folly::toJson(array);
    }
  }
}

TEST(LoomProps, SetGetMergeAndShare) {
  LoomProps props;
  props.set(LoomKey::Opacity, 0.5);
  props.set(LoomKey::Width, 10.0);
  props.set("someLibraryProp", "v");
  EXPECT_EQ(props.size(), 3u);
  EXPECT_EQ(props.begin()->key, LoomKey::Width); // sorted
  EXPECT_EQ(props.get(LoomKey::Opacity)->asDouble(), 0.5);
  EXPECT_EQ(props.get("someLibraryProp")->getString(), "v");
  EXPECT_EQ(props.get("neverRegistered"), nullptr);

  LoomProps shared = props;
  EXPECT_TRUE(shared.sharesWith(props));
  LoomProps patch;
  patch.set(LoomKey::Opacity, 1.0);
  patch.set(LoomKey::Height, nullptr);
  shared.merge(patch);
  EXPECT_FALSE(shared.sharesWith(props)); // copy on write
  EXPECT_EQ(props.get(LoomKey::Opacity)->asDouble(), 0.5);
  EXPECT_EQ(shared.get(LoomKey::Opacity)->asDouble(), 1.0);
  ASSERT_NE(shared.get(LoomKey::Height), nullptr);
  EXPECT_TRUE(shared.get(LoomKey::Height)->isNull()); // a reset stays
  EXPECT_EQ(shared.size(), 4u);
  for (size_t i = 1; i < shared.size(); ++i) {
    EXPECT_LT(shared.begin()[i - 1].key, shared.begin()[i].key);
  }
  EXPECT_TRUE(shared.erase(LoomKey::Height));
  EXPECT_FALSE(shared.erase(LoomKey::Height));
}

TEST(LoomProps, DynamicRoundTrip) {
  folly::dynamic object = folly::dynamic::object("opacity", 0.5)("testID", "row")(
      "transform", folly::dynamic::array(folly::dynamic::object("translateX", 4)))(
      "accessibilityState", folly::dynamic::object("disabled", true))("width", nullptr);
  const auto props = LoomProps::fromDynamic(object);
  EXPECT_EQ(props.size(), 5u);
  EXPECT_TRUE(props.get(LoomKey::Transform)->isTransform());
  EXPECT_EQ(props.toDynamic(), object);
  EXPECT_EQ(LoomProps::fromDynamic(props.toDynamic()), props);
}

TEST(LoomProps, AssignValuesWritesInPlace) {
  LoomProps frame;
  frame.set(LoomKey::Opacity, 0.5);
  auto* transform = new LoomTransform();
  transform->operations.push_back(
      {LoomTransform::Op::TranslateX, LoomTransform::Unit::Number, 0, 4});
  frame.set(LoomKey::Transform, LoomValue::adopt(transform));

  LoomProps kept;
  kept.assignValues(frame); // first time: shares
  EXPECT_TRUE(kept.sharesWith(frame));
  frame = LoomProps(); // the frame is done: `kept` holds the list alone

  LoomProps next;
  next.set(LoomKey::Opacity, 0.75);
  auto* moved = new LoomTransform();
  moved->operations.push_back(
      {LoomTransform::Op::TranslateX, LoomTransform::Unit::Number, 0, 9});
  next.set(LoomKey::Transform, LoomValue::adopt(moved));
  const auto* before = kept.get(LoomKey::Transform)->transform();
  ASSERT_TRUE(kept.isUnique());
  kept.assignValues(next);
  EXPECT_FALSE(kept.sharesWith(next));
  EXPECT_EQ(kept.get(LoomKey::Transform)->transform(), before); // written in place
  EXPECT_EQ(kept.get(LoomKey::Opacity)->asDouble(), 0.75);
  EXPECT_EQ(kept.get(LoomKey::Transform)->transform()->operations[0].value, 9);
  EXPECT_EQ(kept, next);
  EXPECT_TRUE(kept.sameKeys(next));
}

TEST(LoomAnimatedProps, TypedPropsConvertDirectly) {
  AnimatedPropsBuilder builder;
  builder.setOpacity(0.25f);
  Transform transform;
  transform.operations.push_back(
      {TransformOperationType::Translate, ValueUnit(10, UnitType::Point), ValueUnit(0, UnitType::Point),
       ValueUnit(0, UnitType::Point)});
  transform.operations.push_back(
      {TransformOperationType::Rotate, ValueUnit(0, UnitType::Point), ValueUnit(0, UnitType::Point),
       ValueUnit(0.5f, UnitType::Point)});
  builder.setTransform(transform);
  builder.setWidth(yoga::Style::SizeLength::percent(50));
  builder.setHeight(yoga::Style::SizeLength::points(20));
  builder.setFlexGrow(yoga::FloatOptional(1));
  builder.setBackgroundColor(colorFromRGBA(0, 0, 255, 255));
  auto bag = builder.get();
  const auto props = loomPropsFromAnimatedProps(bag);
  EXPECT_TRUE(bag.props.empty()); // consumed

  EXPECT_DOUBLE_EQ(props.get(LoomKey::Opacity)->asDouble(), 0.25);
  const auto* parsed = props.get(LoomKey::Transform)->transform();
  ASSERT_NE(parsed, nullptr);
  ASSERT_EQ(parsed->operations.size(), 2u);
  EXPECT_EQ(parsed->operations[0].op, LoomTransform::Op::TranslateX);
  EXPECT_EQ(parsed->operations[0].value, 10);
  EXPECT_EQ(parsed->operations[1].op, LoomTransform::Op::RotateZ);
  EXPECT_EQ(parsed->operations[1].unit, LoomTransform::Unit::Rad);
  // Layout props, which React Native's serializer drops, arrive as their JS form.
  EXPECT_EQ(props.get(LoomKey::Width)->getString(), "50%");
  EXPECT_DOUBLE_EQ(props.get(LoomKey::Height)->asDouble(), 20);
  EXPECT_DOUBLE_EQ(props.get(LoomKey::FlexGrow)->asDouble(), 1);
  EXPECT_EQ(
      props.get(LoomKey::BackgroundColor)->asInt(),
      static_cast<int32_t>(*colorFromRGBA(0, 0, 255, 255)));
}

TEST(LoomAnimatedProps, RawDynamicAndTypedMerge) {
  AnimatedPropsBuilder builder;
  folly::dynamic raw = folly::dynamic::object("opacity", 0.1)(
      "style", folly::dynamic::object("translucent", true));
  builder.storeDynamic(raw);
  builder.setOpacity(0.9f); // a typed prop wins over the raw one
  auto bag = builder.get();
  bag.loomProps.set(LoomKey::ZIndex, 3);
  const auto props = loomPropsFromAnimatedProps(bag);
  EXPECT_EQ(bag.rawProps, nullptr);
  EXPECT_NEAR(props.get(LoomKey::Opacity)->asDouble(), 0.9, 1e-6);
  EXPECT_EQ(props.get(LoomKey::ZIndex)->asInt(), 3);
  ASSERT_NE(props.get(LoomPropKeys::idOf("translucent")), nullptr); // style hoisted
}

} // namespace facebook::react
