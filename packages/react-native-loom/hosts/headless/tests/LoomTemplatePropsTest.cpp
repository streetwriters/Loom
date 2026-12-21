// The words of a template element in an instance, in the order JS writes them (LoomBuffer.js `placeTemplate`).

#include <gtest/gtest.h>

#include <vector>

#include <react/renderer/loom/binding/LoomTemplateProps.h>

namespace facebook::react::loom_commit {
namespace {

struct WordSource {
  std::vector<double> words;
  size_t at{0};
  int blocksRead{0};

  void need(size_t) {}
  int64_t nextInteger() {
    return static_cast<int64_t>(words.at(at++));
  }
  void readEntries(size_t count, std::vector<Entry>& into) {
    for (size_t i = 0; i < count; i++) {
      const auto slot = static_cast<uint64_t>(words.at(at++));
      auto& entry = into.emplace_back();
      entry.key = static_cast<uint32_t>(slot >> 3);
      entry.kind = static_cast<Kind>(slot & 7);
      entry.number = words.at(at++);
    }
  }
  void readPropsBlock(Op& op) {
    ++blocksRead;
    op.propsBegin = 0;
  }
};

Entry entryOf(uint32_t key, double number) {
  Entry entry;
  entry.key = key;
  entry.number = number;
  return entry;
}

constexpr double slotOf(uint32_t key) {
  return key * 8 + static_cast<uint32_t>(Kind::Number);
}

TEST(LoomTemplateProps, StaticThenDynamicEntriesThenTheStaticStyle) {
  TemplateNode node;
  node.flags = TemplateDynamicProps;
  node.props = {entryOf(1, 10)};
  node.style = {entryOf(9, 90)};
  WordSource source{{1, slotOf(2), 20}};
  std::vector<Entry> entries;
  Op op;
  readTemplateElementProps(source, node, entries, op);
  ASSERT_EQ(entries.size(), 3u);
  EXPECT_EQ(op.propsCount, 2u);
  EXPECT_EQ(entries[0].key, 1u);
  EXPECT_EQ(entries[1].key, 2u);
  EXPECT_EQ(entries[2].key, 9u);
  EXPECT_EQ(op.styleBegin, 2u);
  EXPECT_EQ(op.styleCount, 1);
  EXPECT_EQ(source.at, 3u);
}

TEST(LoomTemplateProps, AFullPropsRootReadsItsBlock) {
  TemplateNode node;
  node.flags = TemplateFullProps;
  WordSource source{{}};
  std::vector<Entry> entries;
  Op op;
  readTemplateElementProps(source, node, entries, op);
  EXPECT_EQ(source.blocksRead, 1);
  EXPECT_EQ(source.at, 0u);
  EXPECT_TRUE(entries.empty());
}

TEST(LoomTemplateProps, ANegativeCountThrowsInsteadOfReading) {
  TemplateNode node;
  node.flags = TemplateDynamicProps;
  WordSource source{{-1}};
  std::vector<Entry> entries;
  Op op;
  EXPECT_THROW(readTemplateElementProps(source, node, entries, op), std::runtime_error);
}

} // namespace
} // namespace facebook::react::loom_commit
