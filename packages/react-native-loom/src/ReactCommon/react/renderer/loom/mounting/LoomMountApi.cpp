/* Copyright (c) Meta Platforms, Inc. and affiliates. */

// The mount pipeline of the Loom API (react/loom/LoomMount.h) over Loom's own batch.

#include <react/loom/LoomMount.h>
#include <react/renderer/loom/core/LoomFunction.h>

#include <react/renderer/loom/core/LoomMountHooks.h>
#include <react/renderer/loom/mounting/LoomLayoutAnimations.h>
#include <react/renderer/loom/mounting/LoomMountBatch.h>

#include <variant>

namespace facebook::react::loom {

namespace {

const Props& asProps(const LoomProps& props) {
  return reinterpret_cast<const Props&>(props);
}

ViewFrame frameOf(const DirectLayoutOperation& op) {
  return ViewFrame{op.x, op.y, op.width, op.height, op.displayType, op.layoutDirection};
}

} // namespace

float TextContent::fontSize() const {
  return content_ != nullptr ? loomFontSizeOf(*content_) : 0;
}

bool TextContent::hasSizesOf(const TextContent& other) const {
  return content_ != nullptr && other.content_ != nullptr &&
      !loomTextSizesDiffer(*content_->string, *other.content_->string);
}

TextContent TextContent::between(const TextContent& from, const TextContent& to, double progress) {
  if (!from || !to) {
    return to;
  }
  return TextContent(loomTextBetween(from.content_, to.content_, progress));
}

void watchTextSizes() {
  loomTextSizesWatched().store(true, std::memory_order_relaxed);
}

MountBatch::MountBatch() = default;
MountBatch::MountBatch(LoomMountBatch* borrowed) : batch_(borrowed) {}
MountBatch::~MountBatch() = default;
MountBatch::MountBatch(MountBatch&& other) noexcept
    : batch_(other.batch_), owned_(std::move(other.owned_)), animationFrame_(other.animationFrame_) {
  other.batch_ = nullptr;
  other.animationFrame_ = false;
}
MountBatch& MountBatch::operator=(MountBatch&& other) noexcept {
  if (this != &other) {
    owned_ = std::move(other.owned_);
    batch_ = other.batch_;
    animationFrame_ = other.animationFrame_;
    other.batch_ = nullptr;
    other.animationFrame_ = false;
  }
  return *this;
}

LoomMountBatch& MountBatch::ensure() {
  if (batch_ == nullptr) {
    owned_ = std::make_unique<LoomMountBatch>();
    owned_->animationFrame = animationFrame_;
    batch_ = owned_.get();
  }
  return *batch_;
}

MountBatch MountBatch::adopt(LoomMountBatch&& batch) {
  MountBatch result;
  result.ensure() = std::move(batch);
  return result;
}
LoomMountBatch& MountBatch::internalBatch() {
  return ensure();
}
LoomMountBatch MountBatch::takeInternal() {
  if (batch_ == nullptr) {
    LoomMountBatch empty;
    empty.animationFrame = animationFrame_;
    return empty;
  }
  LoomMountBatch taken = std::move(*batch_);
  batch_->clear();
  return taken;
}

size_t MountBatch::size() const {
  return batch_ != nullptr ? batch_->operations.size() : 0;
}

MountOp MountBatch::op(size_t index) const {
  return static_cast<MountOp>(batch_->operations.at(index).index());
}

Tag MountBatch::tag(size_t index) const {
  return std::visit([](const auto& op) -> Tag { return op.tag; }, batch_->operations.at(index));
}

Tag MountBatch::parentTag(size_t index) const {
  return std::visit(
      [](const auto& op) -> Tag {
        using T = std::decay_t<decltype(op)>;
        if constexpr (
            std::is_same_v<T, DirectInsertOperation> || std::is_same_v<T, DirectRemoveOperation> ||
            std::is_same_v<T, DirectLayoutOperation>) {
          return op.parentTag;
        } else {
          return 0;
        }
      },
      batch_->operations.at(index));
}

size_t MountBatch::childIndex(size_t index) const {
  return std::visit(
      [](const auto& op) -> size_t {
        using T = std::decay_t<decltype(op)>;
        if constexpr (std::is_same_v<T, DirectInsertOperation> || std::is_same_v<T, DirectRemoveOperation>) {
          return op.index;
        } else {
          return 0;
        }
      },
      batch_->operations.at(index));
}

const std::string& MountBatch::componentName(size_t index) const {
  static const std::string empty;
  const auto* create = std::get_if<DirectCreateOperation>(&batch_->operations.at(index));
  return create != nullptr ? create->componentName : empty;
}

const Props& MountBatch::props(size_t index) const {
  static const LoomProps empty;
  auto& operation = batch_->operations.at(index);
  if (const auto* create = std::get_if<DirectCreateOperation>(&operation)) {
    return asProps(create->props);
  }
  if (const auto* update = std::get_if<DirectUpdatePropsOperation>(&operation)) {
    return asProps(update->props);
  }
  return asProps(empty);
}

void MountBatch::setProps(size_t index, Props props) {
  auto& operation = batch_->operations.at(index);
  if (auto* create = std::get_if<DirectCreateOperation>(&operation)) {
    create->props = std::move(props.internalProps());
    create->parsedProps = nullptr;
  } else if (auto* update = std::get_if<DirectUpdatePropsOperation>(&operation)) {
    update->props = std::move(props.internalProps());
    update->parsedProps = nullptr;
  }
}

std::optional<ViewFrame> MountBatch::frame(size_t index) const {
  const auto& operation = batch_->operations.at(index);
  if (const auto* layout = std::get_if<DirectLayoutOperation>(&operation)) {
    return frameOf(*layout);
  }
  if (const auto* insert = std::get_if<DirectInsertOperation>(&operation); insert != nullptr && insert->hasLayout) {
    return ViewFrame{insert->x, insert->y, insert->width, insert->height, insert->displayType, insert->layoutDirection};
  }
  return std::nullopt;
}

void MountBatch::setFrame(size_t index, const ViewFrame& frame) {
  auto& operation = batch_->operations.at(index);
  const auto write = [&frame](auto& op) {
    op.x = frame.x;
    op.y = frame.y;
    op.width = frame.width;
    op.height = frame.height;
    op.displayType = frame.displayType;
    op.layoutDirection = frame.layoutDirection;
  };
  if (auto* layout = std::get_if<DirectLayoutOperation>(&operation)) {
    write(*layout);
  } else if (auto* insert = std::get_if<DirectInsertOperation>(&operation); insert != nullptr && insert->hasLayout) {
    write(*insert);
  }
}

bool MountBatch::isAnimationFrame() const {
  return batch_ != nullptr ? batch_->animationFrame : animationFrame_;
}
void MountBatch::setAnimationFrame(bool animationFrame) {
  animationFrame_ = animationFrame;
  if (batch_ != nullptr) {
    batch_->animationFrame = animationFrame;
  }
}

void MountBatch::appendLayout(Tag tag, Tag parentTag, const ViewFrame& frame) {
  ensure().append(DirectLayoutOperation{
      tag, parentTag, frame.displayType, frame.layoutDirection, frame.x, frame.y, frame.width, frame.height});
}

void MountBatch::appendProps(Tag tag, Props props) {
  ensure().append(DirectUpdatePropsOperation{tag, std::move(props.internalProps()), nullptr});
}

void MountBatch::setText(Tag tag, const TextContent& content) {
  if (content) {
    ensure().texts.emplace_back(tag, content.internalContent());
  }
}

bool MountBatch::hasTexts() const {
  return batch_ != nullptr && !batch_->texts.empty();
}

MountBatch MountBatch::extract(const std::function<bool(size_t)>& take) {
  MountBatch taken;
  taken.setAnimationFrame(isAnimationFrame());
  if (batch_ == nullptr || batch_->operations.empty()) {
    return taken;
  }
  const auto phases = batch_->operationPhases();
  LoomMountBatch kept;
  kept.animationFrame = batch_->animationFrame;
  kept.requiresTagReplacement = batch_->requiresTagReplacement;
  kept.texts = std::move(batch_->texts);
  for (size_t index = 0; index < batch_->operations.size(); ++index) {
    if (take(index)) {
      taken.ensure().append(std::move(batch_->operations[index]), phases[index]);
    } else {
      kept.append(std::move(batch_->operations[index]), phases[index]);
    }
  }
  *batch_ = std::move(kept);
  return taken;
}

void MountBatch::append(MountBatch&& other) {
  if (other.batch_ == nullptr || other.empty()) {
    return;
  }
  ensure().appendAll(std::move(*other.batch_));
  other.batch_->clear();
}

std::optional<ViewFrame> MountGeometry::frameInSurface(Tag tag) const {
  if (geometry_ == nullptr) {
    return std::nullopt;
  }
  const auto rect = geometry_->layoutFrameInSurface(tag);
  if (!rect.has_value()) {
    return std::nullopt;
  }
  return ViewFrame{
      static_cast<float>(rect->origin.x),
      static_cast<float>(rect->origin.y),
      static_cast<float>(rect->size.width),
      static_cast<float>(rect->size.height)};
}

Tag MountGeometry::parentOf(Tag tag) const {
  return geometry_ != nullptr ? geometry_->parentOf(tag) : 0;
}

size_t MountGeometry::mountedChildCount(Tag tag) const {
  return geometry_ != nullptr ? geometry_->mountedChildCount(tag) : 0;
}

const std::string* MountGeometry::componentNameOf(Tag tag) const {
  return geometry_ != nullptr ? geometry_->componentNameOf(tag) : nullptr;
}

const Props* MountGeometry::propsOf(Tag tag) const {
  if (geometry_ == nullptr) {
    return nullptr;
  }
  return reinterpret_cast<const Props*>(geometry_->propsOf(tag));
}

std::optional<std::pair<float, float>> MountGeometry::viewOriginInSurface(Tag tag) const {
  if (geometry_ == nullptr) {
    return std::nullopt;
  }
  const auto origin = geometry_->nativeOriginInSurface(tag);
  if (!origin.has_value()) {
    return std::nullopt;
  }
  return std::make_pair(static_cast<float>(origin->x), static_cast<float>(origin->y));
}

std::optional<ViewFrame> MountGeometry::previousFrameOf(Tag tag) const {
  if (geometry_ == nullptr) {
    return std::nullopt;
  }
  const auto frame = geometry_->previousFrameOf(tag);
  if (!frame.has_value()) {
    return std::nullopt;
  }
  return ViewFrame{(*frame)[0], (*frame)[1], (*frame)[2], (*frame)[3]};
}

TextContent MountGeometry::textOf(Tag tag) const {
  return geometry_ != nullptr ? TextContent(geometry_->textOf(tag)) : TextContent();
}

TextContent MountGeometry::previousTextOf(Tag tag) const {
  return geometry_ != nullptr ? TextContent(geometry_->previousTextOf(tag)) : TextContent();
}

std::vector<Tag> MountGeometry::resizedTexts() const {
  return geometry_ != nullptr ? geometry_->resizedTexts() : std::vector<Tag>{};
}

void MountHost::apply(SurfaceId surface, MountBatch batch) const {
  if (host_.applyBatch) {
    host_.applyBatch(surface, batch.takeInternal());
  }
}

void MountHost::applyViewProps(const std::vector<std::pair<Tag, Props>>& updates) const {
  if (host_.applyViewProps) {
    host_.applyViewProps(reinterpret_cast<const std::vector<std::pair<Tag, LoomProps>>&>(updates));
  }
}

bool MountHost::applyTextProps(SurfaceId surface, Tag tag, Props props) const {
  return host_.applyTextProps && host_.applyTextProps(surface, tag, std::move(props.internalProps()));
}

bool MountHost::isSurfaceActive(SurfaceId surface) const {
  return host_.isSurfaceActive && host_.isSurfaceActive(surface);
}

std::shared_ptr<void> MountHost::stateOf(const std::string& name, const std::function<std::shared_ptr<void>()>& make) const {
  return host_.slot<void>(name, make);
}

} // namespace facebook::react::loom
