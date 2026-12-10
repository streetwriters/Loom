/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#include <gtest/gtest.h>

#include <react/renderer/loom/paint/LoomPaint.h>
#include <react/renderer/loom/core/LoomSources.h>

#include <folly/json.h>

#include <react/renderer/loom/core/LoomExtensions.h>

#include <cmath>

namespace facebook::react {

namespace {

constexpr Tag kTag = 9001;

folly::dynamic json(const char* text) {
  return folly::parseJson(text);
}

std::vector<float> frameOf(const char* program, double w = 100, double h = 50, double now = 0, Tag tag = kTag) {
  LoomPaint::shared().setProgram(tag, json(program));
  LoomPaint::shared().setSize(tag, w, h);
  std::vector<float> out;
  EXPECT_TRUE(LoomPaint::shared().frameFor(tag, now, out));
  return out;
}

struct Cleanup {
  ~Cleanup() {
    LoomPaint::shared().dropTag(kTag);
    LoomPaint::shared().dropTag(kTag + 1);
  }
};


struct Decoded {
  std::vector<int> ops;
  std::vector<int> fills; // fill kind per shape
};

// Walks a frame by the opcode layout; fails the test when it does not end exactly at `total`.
Decoded decode(const std::vector<float>& f) {
  Decoded out;
  size_t i = LoomPaint::kHeader;
  const auto paint = [&]() {
    const int kind = static_cast<int>(f[i++]);
    if (kind == 1) {
      i += 4;
    } else if (kind >= 2) {
      i += kind == 2 ? 4 : 3;
      const int stops = static_cast<int>(f[i++]);
      i += static_cast<size_t>(stops) * 5;
    }
    return kind;
  };
  while (i < f.size()) {
    const int op = static_cast<int>(f[i++]);
    out.ops.push_back(op);
    switch (op) {
      case LoomPaint::kRRect: i += 8; break;
      case LoomPaint::kCircle: i += 3; break;
      case LoomPaint::kOval: i += 4; break;
      case LoomPaint::kLine: i += 4; break;
      case LoomPaint::kArc: i += 6; break;
      case LoomPaint::kPath: {
        i += 1;
        const int n = static_cast<int>(f[i++]);
        static const int counts[] = {2, 2, 4, 6, 0};
        for (int k = 0; k < n; ++k) {
          i += 1 + static_cast<size_t>(counts[static_cast<int>(f[i])]);
        }
        break;
      }
      case LoomPaint::kText: {
        i += 5;
        i += 1 + static_cast<size_t>(f[i]);
        i += 1 + static_cast<size_t>(f[i]);
        break;
      }
      case LoomPaint::kPush: i += 7; continue;
      case LoomPaint::kPop: continue;
      case LoomPaint::kClipRRect: i += 8; continue;
      default: ADD_FAILURE() << "unknown op " << op; return out;
    }
    i += 2; // opacity, blend
    out.fills.push_back(paint());
    if (f[i++] > 0) {
      i += 2;
      paint();
    }
    if (f[i++] > 0) {
      i += 6;
    }
  }
  EXPECT_EQ(i, f.size());
  return out;
}

} // namespace

TEST(LoomPaint, HeaderAndRoundRect) {
  Cleanup cleanup;
  const auto f = frameOf(
      R"({"v":1,"bleed":[8,8,8,8],"below":[{"t":"roundRect","x":0,"y":0,"w":["size",0],"h":["size",1],"radius":12,"fill":-16776961}],"above":[]})");
  ASSERT_GE(f.size(), LoomPaint::kHeader + 9);
  EXPECT_EQ(f[0], 1);
  for (int i = 1; i <= 4; ++i) {
    EXPECT_EQ(f[i], 8);
  }
  EXPECT_EQ(f[5], static_cast<float>(f.size()));
  EXPECT_EQ(f[6], static_cast<float>(f.size()));
  int i = LoomPaint::kHeader;
  EXPECT_EQ(f[i++], static_cast<float>(LoomPaint::kRRect));
  EXPECT_EQ(f[i++], 0);
  EXPECT_EQ(f[i++], 0);
  EXPECT_EQ(f[i++], 100);
  EXPECT_EQ(f[i++], 50);
  for (int r = 0; r < 4; ++r) {
    EXPECT_EQ(f[i++], 12);
  }
  EXPECT_EQ(f[i++], 1); // opacity
  EXPECT_EQ(f[i++], 0); // blend
  EXPECT_EQ(f[i++], 1); // solid fill
  EXPECT_NEAR(f[i++], 0, 1e-6); // r (0xff0000ff is opaque blue)
  EXPECT_NEAR(f[i++], 0, 1e-6);
  EXPECT_NEAR(f[i++], 1, 1e-6);
  EXPECT_NEAR(f[i++], 1, 1e-6);
  EXPECT_EQ(f[i++], 0); // no stroke
  EXPECT_EQ(f[i++], 0); // no shadow
  EXPECT_EQ(i, static_cast<int>(f.size()));
}

TEST(LoomPaint, ResolutionRules) {
  Cleanup cleanup;
  // Radii clamp to half the shorter side; a negative size, a NaN radius and an empty shape draw nothing wrong.
  auto f = frameOf(
      R"({"v":1,"below":[
        {"t":"roundRect","x":0,"y":0,"w":40,"h":20,"radius":999,"fill":-1},
        {"t":"roundRect","x":0,"y":0,"w":-5,"h":20,"radius":1,"fill":-1},
        {"t":"circle","x":5,"y":5,"radius":0,"fill":-1},
        {"t":"circle","x":5,"y":5,"radius":3,"opacity":0,"fill":-1},
        {"t":"circle","x":5,"y":5,"radius":3}
      ],"above":[]})");
  const int op = LoomPaint::kHeader;
  EXPECT_EQ(f[op], static_cast<float>(LoomPaint::kRRect));
  EXPECT_EQ(f[op + 5], 10);
  EXPECT_EQ(f[op + 8], 10);
  // Only the first shape was emitted.
  EXPECT_EQ(f[6], static_cast<float>(op + 1 + 8 + 2 + 1 + 4 + 1 + 1));
}

TEST(LoomPaint, ExpressionsAndSources) {
  Cleanup cleanup;
  auto f = frameOf(
      R"({"v":1,"below":[{"t":"circle","x":["mul",["size",0],0.5],"y":["add",["source",77,0],1],"radius":4,"fill":-1}],"above":[]})",
      200,
      80);
  const int op = LoomPaint::kHeader;
  EXPECT_EQ(f[op + 1], 100);
  EXPECT_EQ(f[op + 2], 1);
  LoomSources::shared().setValue(77, 0, 30);
  std::vector<float> g;
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, 0.1, g));
  EXPECT_EQ(g[op + 2], 31);
}

TEST(LoomPaint, AProgramReadingMotionStartsTheSensorsUntilItIsRemoved) {
  Cleanup cleanup;
  std::vector<bool> motion;
  LoomPaint::setMotionHandler([&motion](bool on) { motion.push_back(on); });
  const auto id = LoomSources::kSignalBase | (LoomPaint::kMotionSignal + 2);
  const std::string program =
      R"({"v":1,"below":[{"t":"circle","x":0,"y":["source",)" + std::to_string(id) + R"(,0],"radius":4,"fill":-1}],"above":[]})";
  frameOf(program.c_str());
  EXPECT_EQ(motion, (std::vector<bool>{true}));
  LoomPaint::shared().removeProgram(kTag);
  EXPECT_EQ(motion, (std::vector<bool>{true, false}));
  LoomPaint::setMotionHandler(nullptr);
}

TEST(LoomPaint, FrameUsesTheDrawnSize) {
  Cleanup cleanup;
  auto f = frameOf(R"({"v":1,"below":[{"t":"circle","x":["size",0],"y":0,"radius":4,"fill":-1}],"above":[]})", 200, 80);
  const int op = LoomPaint::kHeader;
  EXPECT_EQ(f[op + 1], 200);
  std::vector<float> g;
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, 0.1, g, 120, 60));
  EXPECT_EQ(g[op + 1], 120);
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, 0.2, g));
  EXPECT_EQ(g[op + 1], 200);
}

TEST(LoomPaint, SourceChangeInvalidatesReaders) {
  Cleanup cleanup;
  static std::vector<Tag> invalidated;
  invalidated.clear();
  LoomPaint::setInvalidator([](Tag tag) { invalidated.push_back(tag); });
  frameOf(R"({"v":1,"below":[{"t":"circle","x":0,"y":["source",78,1],"radius":4,"fill":-1}],"above":[]})");
  invalidated.clear();
  LoomSources::shared().setValue(78, 1, 5);
  EXPECT_EQ(std::count(invalidated.begin(), invalidated.end(), kTag), 1);
  invalidated.clear();
  LoomSources::shared().setValue(79, 1, 5); // not read by the program
  EXPECT_TRUE(invalidated.empty());
  LoomPaint::setInvalidator(nullptr);
}

TEST(LoomPaint, GradientsSortAndDegrade) {
  Cleanup cleanup;
  auto f = frameOf(
      R"({"v":1,"below":[
        {"t":"rect","x":0,"y":0,"w":10,"h":10,"fill":{"g":"linear","from":[0,0],"to":[10,0],"stops":[[1,-65536],[0,-16711936]]}},
        {"t":"rect","x":0,"y":0,"w":10,"h":10,"fill":{"g":"radial","center":[5,5],"radius":0,"stops":[[0,-65536],[1,-16711936]]}},
        {"t":"rect","x":0,"y":0,"w":10,"h":10,"fill":{"g":"sweep","center":[5,5],"start":90,"stops":[[0.5,-65536]]}}
      ],"above":[]})");
  int i = LoomPaint::kHeader + 9 + 2; // after the first op's geometry, opacity and blend
  EXPECT_EQ(f[i], 2); // linear
  EXPECT_EQ(f[i + 5], 2); // two stops
  EXPECT_EQ(f[i + 6], 0); // sorted: position 0 first
  EXPECT_NEAR(f[i + 8], 1, 1e-6); // green
  // The radial gradient with radius 0 and the one-stop sweep are solid.
  const auto d = decode(f);
  ASSERT_EQ(d.fills.size(), 3u);
  EXPECT_EQ(d.fills[0], 2);
  EXPECT_EQ(d.fills[1], 1);
  EXPECT_EQ(d.fills[2], 1);
}

TEST(LoomPaint, GroupsEachAndTouch) {
  Cleanup cleanup;
  const char* program =
      R"({"v":1,"below":[
        {"t":"group","alpha":0.5,"translate":[10,20],"scale":[2,2],"rotate":90,"origin":[0,0],"clip":{"t":"roundRect","x":0,"y":0,"w":10,"h":10,"radius":2},
         "items":[{"t":"rect","x":0,"y":0,"w":5,"h":5,"fill":-1}]},
        {"t":"each","list":"taps","life":500,"items":[{"t":"circle","x":["item","x"],"y":["item","y"],"radius":["add",["item","age"],1],"fill":-1}]}
      ],"above":[]})";
  auto f = frameOf(program, 100, 100, 1.0);
  int i = LoomPaint::kHeader;
  EXPECT_EQ(f[i++], static_cast<float>(LoomPaint::kPush));
  EXPECT_FLOAT_EQ(f[i++], 0.5f);
  EXPECT_NEAR(f[i++], 0, 1e-5); // a = cos90 * 2
  EXPECT_NEAR(f[i++], 2, 1e-5); // b = sin90 * 2
  EXPECT_NEAR(f[i++], -2, 1e-5); // c
  EXPECT_NEAR(f[i++], 0, 1e-5); // d
  EXPECT_NEAR(f[i++], 10, 1e-5);
  EXPECT_NEAR(f[i++], 20, 1e-5);
  EXPECT_EQ(f[i], static_cast<float>(LoomPaint::kClipRRect));

  EXPECT_TRUE(LoomPaint::shared().wantsTouch(kTag));
  const auto countCircles = [](const std::vector<float>& frame) {
    const auto d = decode(frame);
    return static_cast<int>(std::count(d.ops.begin(), d.ops.end(), static_cast<int>(LoomPaint::kCircle)));
  };
  LoomPaint::shared().touched(kTag, LoomPaint::kDown, 30, 40, 1.0);
  LoomPaint::shared().touched(kTag, LoomPaint::kUp, 30, 40, 1.1);
  std::vector<float> g;
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, 1.2, g));
  EXPECT_EQ(countCircles(g), 1);
  EXPECT_TRUE(LoomPaint::shared().animating(kTag));
  // After the entry outlives its life, the list is empty and the view stops animating.
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, 2.0, g));
  EXPECT_EQ(countCircles(g), 0);
  EXPECT_FALSE(LoomPaint::shared().animating(kTag));
}

TEST(LoomPaint, SpringFollowsAndSettles) {
  Cleanup cleanup;
  const char* program =
      R"({"v":1,"below":[{"t":"circle","x":["spring",["source",80,0],200,20,1],"y":0,"radius":3,"fill":-1}],"above":[]})";
  frameOf(program, 100, 100, 0.0);
  LoomSources::shared().setValue(80, 0, 100);
  std::vector<float> f;
  const int op = LoomPaint::kHeader;
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, 0.016, f)); // sees the new target, starts moving
  EXPECT_TRUE(LoomPaint::shared().animating(kTag));
  double t = 0.016;
  for (int k = 0; k < 600 && LoomPaint::shared().animating(kTag); ++k) {
    t += 0.016;
    ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, t, f));
  }
  EXPECT_FALSE(LoomPaint::shared().animating(kTag));
  EXPECT_NEAR(f[op + 1], 100, 0.5);
}


// The program JavaScript's paint() builds for a glowing card (a gradient base, a spotlight under the finger, a sweep
// border driven by the clock, and a ripple per tap in front).
TEST(LoomPaint, ProgramBuiltByJavaScript) {
  Cleanup cleanup;
  const char* program = R"JSON({"v":1,"bleed":[32,32,32,32],"below":[{"t":"roundRect","x":0,"y":0,"w":["size",0],"h":["size",1],"fill":4279178272,"shadow":{"color":4284603131,"blur":28,"dx":0,"dy":0},"radius":20},{"t":"roundRect","x":0,"y":0,"w":["size",0],"h":["size",1],"fill":{"g":"linear","from":[0,0],"to":[["size",0],["size",1]],"stops":[[0,4280166986],[0.5,4279178272],[1,4280950346]]},"radius":20},{"t":"roundRect","x":0,"y":0,"w":["size",0],"h":["size",1],"fill":{"g":"radial","center":[["touch","x"],["touch","y"]],"radius":160,"stops":[[0,["alpha",4284603131,0.35]],[1,0]]},"radius":20},{"t":"roundRect","x":0,"y":0,"w":["size",0],"h":["size",1],"stroke":{"paint":{"g":"sweep","center":[["div",["size",0],2],["div",["size",1],2]],"start":["add",0,["mul",["sub",360,0],["clamp",["div",["mul",["clock"],1000],6000],0,1]]],"stops":[[0,4284603131],[0.3333333333333333,4290807036],[0.6666666666666666,4294210230],[1,4284603131]]},"width":2},"radius":20}],"above":[{"t":"each","list":"taps","max":8,"life":600,"items":[{"t":"circle","x":["item","x"],"y":["item","y"],"radius":["add",0,["mul",["sub",["size",0],0],["clamp",["div",["mul",["item","age"],1000],600],0,1]]],"fill":["alpha",4284603131,["mul",["sub",1,["clamp",["div",["mul",["item","age"],1000],600],0,1]],0.35]]}]}]})JSON";
  LoomPaint::shared().setProgram(kTag, json(program));
  LoomPaint::shared().setSize(kTag, 320, 200);
  EXPECT_TRUE(LoomPaint::shared().wantsTouch(kTag));
  std::vector<float> f;
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, 1.0, f));
  EXPECT_EQ(f[1], 32);
  auto d = decode(f);
  EXPECT_EQ(std::count(d.ops.begin(), d.ops.end(), static_cast<int>(LoomPaint::kRRect)), 4);
  EXPECT_EQ(std::count(d.ops.begin(), d.ops.end(), static_cast<int>(LoomPaint::kCircle)), 0);
  EXPECT_TRUE(LoomPaint::shared().animating(kTag)); // the border reads the clock
  LoomPaint::shared().touched(kTag, LoomPaint::kDown, 100, 50, 1.1);
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, 1.2, f));
  d = decode(f);
  EXPECT_EQ(std::count(d.ops.begin(), d.ops.end(), static_cast<int>(LoomPaint::kCircle)), 1);
  // The ripple is in the section drawn in front of the children.
  const auto above = static_cast<size_t>(f[5]);
  EXPECT_EQ(f[above], static_cast<float>(LoomPaint::kCircle));
  EXPECT_FLOAT_EQ(f[above + 1], 100);
  EXPECT_FLOAT_EQ(f[above + 2], 50);
}

TEST(LoomPaint, ExportEvaluatesWithoutAView) {
  std::vector<float> f;
  ASSERT_TRUE(LoomPaint::shared().evaluate(
      json(R"({"v":1,"bleed":[4,4,4,4],"below":[{"t":"oval","x":0,"y":0,"w":["size",0],"h":["size",1],"fill":-1}],"above":[]})"), 60, 30, 0, f));
  EXPECT_EQ(f[LoomPaint::kHeader + 3], 60);
  EXPECT_EQ(f[LoomPaint::kHeader + 4], 30);
}

TEST(LoomPaint, MalformedProgramsThrow) {
  Cleanup cleanup;
  const auto bad = [](const char* program) {
    EXPECT_THROW(LoomPaint::shared().setProgram(kTag, json(program)), std::invalid_argument) << program;
  };
  bad(R"({"v":2,"below":[],"above":[]})");
  bad(R"({"v":1,"below":[{"t":"star"}],"above":[]})");
  bad(R"({"v":1,"below":[{"t":"circle","x":["nope"],"y":0,"radius":1}],"above":[]})");
  bad(R"({"v":1,"below":[{"t":"circle","x":["item","x"],"y":0,"radius":1}],"above":[]})");
  bad(R"({"v":1,"below":[{"t":"each","list":"taps","items":[{"t":"each","list":"taps","items":[]}]}],"above":[]})");
  bad(R"({"v":1,"below":[{"t":"each","list":"taps","items":[{"t":"circle","x":["spring",["item","x"],100,10,1],"y":0,"radius":1}]}],"above":[]})");
  bad(R"({"v":1,"below":[{"t":"path","d":[["M",1]]}],"above":[]})");
  EXPECT_FALSE(LoomPaint::shared().has(kTag));
}

TEST(LoomPaint, ClockLoopsWithMod) {
  Cleanup cleanup;
  const char* program =
      R"({"v":1,"below":[{"t":"circle","x":["div",["mod",["mul",["clock"],1000],500],500],"y":["mod",-1,3],"radius":4,"fill":-1}],"above":[]})";
  frameOf(program, 100, 100, 10.0);
  std::vector<float> f;
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, 10.125, f)); // 125 ms into a 500 ms loop
  EXPECT_NEAR(f[LoomPaint::kHeader + 1], 0.25, 1e-5);
  EXPECT_NEAR(f[LoomPaint::kHeader + 2], 2, 1e-5);
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, 10.6, f)); // 600 ms: wrapped
  EXPECT_NEAR(f[LoomPaint::kHeader + 1], 0.2, 1e-4);
}

TEST(LoomPaint, NonFiniteNumbersBecomeZero) {
  Cleanup cleanup;
  auto f = frameOf(R"({"v":1,"below":[{"t":"circle","x":["div",1,0],"y":["mul",["source",81,0],1],"radius":4,"fill":-1}],"above":[]})");
  EXPECT_EQ(f[LoomPaint::kHeader + 1], 0);
  EXPECT_EQ(f[LoomPaint::kHeader + 2], 0);
}

TEST(LoomPaint, ProgramReplacementAndDrop) {
  Cleanup cleanup;
  frameOf(R"({"v":1,"below":[{"t":"circle","x":1,"y":1,"radius":1,"fill":-1}],"above":[]})");
  auto f = frameOf(R"({"v":1,"below":[],"above":[]})");
  EXPECT_EQ(f.size(), static_cast<size_t>(LoomPaint::kHeader));
  LoomPaint::shared().removeProgram(kTag);
  std::vector<float> out;
  EXPECT_FALSE(LoomPaint::shared().frameFor(kTag, 0, out));
}

TEST(LoomPaint, TrimCutsTheStrokeToAPartOfItsLength) {
  Cleanup cleanup;
  const auto f = frameOf(
      R"({"v":1,"below":[{"t":"path","d":[["M",0,0],["L",100,0]],"trim":[0.25,0.75],"stroke":{"paint":-1,"width":2}}],"above":[]})");
  size_t i = LoomPaint::kHeader;
  EXPECT_EQ(f[i++], static_cast<float>(LoomPaint::kPath));
  i += 1;
  ASSERT_EQ(f[i++], 2);
  EXPECT_EQ(f[i + 1], 25);
  EXPECT_EQ(f[i + 4], 75);
  EXPECT_EQ(decode(f).ops.size(), 1u);
}

TEST(LoomPaint, DashSplitsTheStrokeAndFillStaysWhole) {
  Cleanup cleanup;
  const auto f = frameOf(
      R"({"v":1,"below":[{"t":"path","d":[["M",0,0],["L",100,0]],"dash":[10,10],"stroke":{"paint":-1,"width":2}}],"above":[]})");
  EXPECT_EQ(f[LoomPaint::kHeader + 2], 10);
  decode(f);
  const auto g = frameOf(
      R"({"v":1,"below":[{"t":"path","d":[["M",0,0],["L",100,0],["L",100,50],["Z"]],"fill":-1,"trim":[0,0.5],"stroke":{"paint":-1,"width":2}}],"above":[]})");
  const auto ops = decode(g).ops;
  ASSERT_EQ(ops.size(), 2u);
  EXPECT_EQ(ops[0], static_cast<int>(LoomPaint::kPath));
}

TEST(LoomPaint, TextIsEncodedAsCodePointsBeforeItsStyle) {
  Cleanup cleanup;
  const auto f = frameOf(
      R"({"v":1,"below":[{"t":"text","x":4,"y":20,"size":16,"weight":700,"align":"center","family":"serif","text":"Aé€😀","fill":-1}],"above":[]})");
  size_t i = LoomPaint::kHeader;
  EXPECT_EQ(f[i++], static_cast<float>(LoomPaint::kText));
  EXPECT_EQ(f[i], 4);
  EXPECT_EQ(f[i + 2], 16);
  EXPECT_EQ(f[i + 3], 700);
  EXPECT_EQ(f[i + 4], 1); // center
  i += 5;
  ASSERT_EQ(f[i++], 5); // serif
  i += 5;
  ASSERT_EQ(f[i++], 4);
  EXPECT_EQ(f[i], 'A');
  EXPECT_EQ(f[i + 1], 0xE9);
  EXPECT_EQ(f[i + 2], 0x20AC);
  EXPECT_EQ(f[i + 3], 0x1F600);
  EXPECT_EQ(decode(f).ops.size(), 1u);
}

TEST(LoomPaint, NoiseIsSmoothBoundedAndRepeatable) {
  Cleanup cleanup;
  const char* program =
      R"({"v":1,"below":[{"t":"circle","x":["noise",["mul",["clock"],10]],"y":["noise",["clock"],3],"radius":4,"fill":-1}],"above":[]})";
  double previous = 0;
  for (int i = 0; i <= 200; ++i) {
    const auto f = frameOf(program, 100, 50, 0.0 + i * 0.005);
    const double x = f[LoomPaint::kHeader + 1];
    EXPECT_LE(std::abs(x), 1.0);
    if (i > 0) {
      EXPECT_LT(std::abs(x - previous), 0.2);
    }
    previous = x;
  }
  auto x1 = frameOf(program, 100, 50, 0.37);
  auto x2 = frameOf(program, 100, 50, 0.37);
  x1[11] = x2[11] = 0; // each setProgram gets its own id
  EXPECT_EQ(x1, x2);
}

TEST(LoomPaint, PressesGoToTheTopmostShapeWithHandlersAndItsGroups) {
  Cleanup cleanup;
  std::vector<std::pair<int, std::vector<int>>> got;
  LoomPaint::setHitHandler([&](Tag, int kind, std::vector<int> ids, double, double) { got.emplace_back(kind, ids); });
  LoomPaint::shared().setProgram(
      kTag,
      json(R"({"v":1,"below":[
        {"t":"rect","x":0,"y":0,"w":100,"h":50,"fill":-1},
        {"t":"group","hit":9,"translate":[50,0],"items":[
          {"t":"circle","x":10,"y":25,"radius":10,"fill":-1,"hit":3},
          {"t":"circle","x":10,"y":25,"radius":4,"fill":-1}]}],"above":[]})"));
  LoomPaint::shared().setSize(kTag, 100, 50);
  const auto press = [&](double x, double y) {
    LoomPaint::shared().touched(kTag, LoomPaint::kDown, x, y, 1);
    LoomPaint::shared().touched(kTag, LoomPaint::kUp, x, y, 1.1);
  };
  press(5, 5); // the background has no handlers: nothing is pressed
  EXPECT_TRUE(got.empty());
  press(60, 25); // the group's own small circle on top: the group's handlers
  ASSERT_EQ(got.size(), 3u);
  EXPECT_EQ(got[1].second, (std::vector<int>{9}));
  got.clear();
  press(52, 25); // the big circle with its own handlers
  ASSERT_EQ(got.size(), 3u);
  EXPECT_EQ(got[0].first, static_cast<int>(LoomPaint::kPressIn));
  EXPECT_EQ(got[1].first, static_cast<int>(LoomPaint::kPress));
  EXPECT_EQ(got[2].first, static_cast<int>(LoomPaint::kPressOut));
  EXPECT_EQ(got[1].second, (std::vector<int>{3, 9}));
  got.clear();
  press(95, 25); // outside the circle
  EXPECT_TRUE(got.empty());
  LoomPaint::shared().touched(kTag, LoomPaint::kDown, 52, 25, 2);
  LoomPaint::shared().touched(kTag, LoomPaint::kUp, 95, 25, 2.1); // lifted off the shape: out without press
  ASSERT_EQ(got.size(), 2u);
  EXPECT_EQ(got[1].first, static_cast<int>(LoomPaint::kPressOut));
  LoomPaint::setHitHandler(nullptr);
}

TEST(LoomPaint, AWarpAloneHasNoShapesAndEvaluatesItsNumbers) {
  Cleanup cleanup;
  LoomPaint::shared().setProgram(
      kTag, json(R"({"v":1,"below":[],"above":[],"warp":{"kind":3,"args":[10,["size",1],70,0.5,0,0,0,0]}})"));
  EXPECT_FALSE(LoomPaint::shared().has(kTag));
  ASSERT_TRUE(LoomPaint::shared().hasWarp(kTag));
  float out[LoomPaint::kWarpFloats];
  ASSERT_TRUE(LoomPaint::shared().warpFor(kTag, 1, 100, 50, out));
  EXPECT_EQ(out[0], 3);
  EXPECT_EQ(out[1], 10);
  EXPECT_EQ(out[2], 50); // the view's height
  EXPECT_EQ(out[3], 70);
  EXPECT_EQ(out[LoomPaint::kWarpArgs + 1], 100);
  EXPECT_EQ(out[LoomPaint::kWarpArgs + 2], 50);
}

TEST(LoomPaint, AProgramWithFpsIsDueOnlyOnceEveryInterval) {
  Cleanup cleanup;
  LoomPaint::shared().setProgram(kTag, json(R"({"v":1,"below":[],"above":[],"fps":30})"));
  EXPECT_TRUE(LoomPaint::shared().frameDue(kTag, 1.000));
  EXPECT_FALSE(LoomPaint::shared().frameDue(kTag, 1.0167)); // one 60 Hz frame later
  EXPECT_TRUE(LoomPaint::shared().frameDue(kTag, 1.0334));
  LoomPaint::shared().setProgram(kTag, json(R"({"v":1,"below":[],"above":[]})"));
  EXPECT_TRUE(LoomPaint::shared().frameDue(kTag, 1.0334));
  EXPECT_TRUE(LoomPaint::shared().frameDue(kTag, 1.0335));
}

TEST(LoomPaint, TheLongestConstantRunOfEachSectionIsMarkedAndStaysTheSameAcrossFrames) {
  Cleanup cleanup;
  const char* program =
      R"({"v":1,"below":[
        {"t":"circle","x":["mul",["clock"],10],"y":5,"radius":3,"fill":-1},
        {"t":"rect","x":0,"y":0,"w":50,"h":20,"fill":-1},
        {"t":"group","translate":[5,5],"items":[{"t":"circle","x":2,"y":2,"radius":4,"fill":-16776961}]},
        {"t":"circle","x":["mul",["clock"],10],"y":6,"radius":3,"fill":-1},
        {"t":"rect","x":0,"y":0,"w":9,"h":9,"fill":-1}],
        "above":[{"t":"line","x0":0,"y0":0,"x1":9,"y1":9,"stroke":{"paint":-1,"width":1}}]})";
  const auto a = frameOf(program, 100, 50, 0.0);
  std::vector<float> b;
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, 0.5, b));
  const size_t start = static_cast<size_t>(a[7]), end = static_cast<size_t>(a[8]);
  ASSERT_GT(start, static_cast<size_t>(LoomPaint::kHeader)); // a moving circle comes first
  ASSERT_GT(end, start);
  ASSERT_LT(end, static_cast<size_t>(a[5]));
  EXPECT_EQ(a[7], b[7]);
  EXPECT_EQ(a[8], b[8]);
  EXPECT_TRUE(std::equal(a.begin() + start, a.begin() + end, b.begin() + start)); // the run has the same bits
  EXPECT_NE(std::vector<float>(a.begin() + LoomPaint::kHeader, a.begin() + start), std::vector<float>(b.begin() + LoomPaint::kHeader, b.begin() + start));
  EXPECT_EQ(a[9], a[5]); // a single constant item is too short to keep
  EXPECT_EQ(a[10], a[5]);
  const auto c = frameOf(R"({"v":1,"below":[{"t":"rect","x":0,"y":0,"w":["size",0],"h":5,"fill":-1}],"above":[]})");
  EXPECT_EQ(c[7], static_cast<float>(LoomPaint::kHeader)); // nothing constant
  EXPECT_EQ(c[8], static_cast<float>(LoomPaint::kHeader));
  EXPECT_NE(a[11], c[11]); // another program, another id
}

TEST(LoomPaint, ViewsWithTheSameProgramShareOneCompiledProgram) {
  Cleanup cleanup;
  const auto program = json(R"({"v":1,"below":[{"t":"rect","x":0,"y":0,"w":5,"h":5,"fill":-1}],"above":[]})");
  const auto other = json(R"({"v":1,"below":[{"t":"rect","x":0,"y":0,"w":6,"h":5,"fill":-1}],"above":[]})");
  LoomPaint::shared().setProgram(kTag, program);
  LoomPaint::shared().setProgram(kTag + 1, program);
  std::vector<float> a, b;
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag, 0, a));
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag + 1, 0, b));
  EXPECT_EQ(a[11], b[11]);
  LoomPaint::shared().setProgram(kTag + 1, other);
  ASSERT_TRUE(LoomPaint::shared().frameFor(kTag + 1, 0, b));
  EXPECT_NE(a[11], b[11]);
}

TEST(LoomPaintSources, MotionSensorsRunWhileABindingReadsAMotionChannel) {
  std::vector<bool> motion;
  LoomPaint::setMotionHandler([&motion](bool on) { motion.push_back(on); });
  auto& sources = LoomSources::shared();
  const auto gravityY = LoomSources::kSignalBase | (LoomPaint::kMotionSignal + 1);
  const auto shake = LoomSources::kSignalBase | (LoomPaint::kMotionSignal + 6);
  sources.bind(9994, folly::dynamic::object("props", folly::dynamic::object("opacity", folly::dynamic::array("source", gravityY, 0))));
  sources.bind(9995, folly::dynamic::object("props", folly::dynamic::object("opacity", folly::dynamic::array("source", shake, 0))));
  EXPECT_EQ(motion, (std::vector<bool>{true})); // one start for both
  sources.unbind(9994);
  EXPECT_EQ(motion.size(), 1u);
  sources.unbind(9995);
  EXPECT_EQ(motion, (std::vector<bool>{true, false}));
  LoomPaint::setMotionHandler(nullptr);
}

void loomRegisterPaint();

TEST(LoomPaintExtension, DefinesItsPropsAndFunctions) {
  LoomExtensions::reset();
  loomRegisterPaint();
  EXPECT_TRUE(LoomExtensions::active());
  LoomValue result;
  EXPECT_TRUE(LoomExtensions::callFunction("loom.paint.watchHits", {}, result));
  LoomExtensions::reset();
}

} // namespace facebook::react
