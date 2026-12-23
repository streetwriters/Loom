/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <cstddef>
#include <functional>
#include <new>
#include <type_traits>
#include <utility>

namespace facebook::react {

template <typename Signature>
class LoomFunction;

/**
 * `std::function` for Loom's own code. Same rules (copyable, empty when made from null, `bad_function_call` when an
 * empty one is called), without the class, type name and five functions the standard one generates per callable: a
 * callable costs its body and, unless it is trivially copyable, one function that copies, moves and destroys it.
 *
 * An empty one passed where a `std::function` is taken makes a non-empty `std::function`: check it first.
 */
template <typename R, typename... Args>
class LoomFunction<R(Args...)> {
  static constexpr std::size_t kInlineSize = 3 * sizeof(void*);

  union Storage {
    alignas(std::max_align_t) unsigned char bytes[kInlineSize];
    void* heap;
  };

  enum class Operation { Copy, Move, Destroy };

  template <typename T>
  using Parameter = std::conditional_t<std::is_scalar_v<T>, T, T&&>;

  using Call = R (*)(const Storage&, Parameter<Args>...);
  using Manage = void (*)(Operation, Storage&, Storage*);

  template <typename F>
  static constexpr bool kInline = sizeof(F) <= kInlineSize && alignof(F) <= alignof(std::max_align_t) &&
      std::is_nothrow_move_constructible_v<F>;

  template <typename F>
  static F& callable(const Storage& storage) {
    if constexpr (kInline<F>) {
      return *std::launder(reinterpret_cast<F*>(const_cast<unsigned char*>(storage.bytes)));
    } else {
      return *static_cast<F*>(storage.heap);
    }
  }

  template <typename F>
  static R call(const Storage& storage, Parameter<Args>... args) {
    if constexpr (std::is_void_v<R>) {
      std::invoke(callable<F>(storage), std::forward<Args>(args)...);
    } else {
      return std::invoke(callable<F>(storage), std::forward<Args>(args)...);
    }
  }

  template <typename F>
  static void manage(Operation operation, Storage& target, Storage* source) {
    if (operation == Operation::Destroy) {
      if constexpr (kInline<F>) {
        callable<F>(target).~F();
      } else {
        delete static_cast<F*>(target.heap);
      }
    } else if (operation == Operation::Copy) {
      if constexpr (kInline<F>) {
        ::new (static_cast<void*>(target.bytes)) F(std::as_const(callable<F>(*source)));
      } else {
        target.heap = new F(std::as_const(callable<F>(*source)));
      }
    } else if constexpr (kInline<F>) {
      ::new (static_cast<void*>(target.bytes)) F(std::move(callable<F>(*source)));
      callable<F>(*source).~F();
    } else {
      target.heap = source->heap;
    }
  }

  template <typename T>
  static constexpr bool kNullable = std::is_pointer_v<T> || std::is_member_pointer_v<T>;
  template <typename S>
  static constexpr bool kNullable<std::function<S>> = true;
  template <typename S>
  static constexpr bool kNullable<LoomFunction<S>> = true;

 public:
  using result_type = R;

  LoomFunction() noexcept = default;
  LoomFunction(std::nullptr_t) noexcept {}

  template <
      typename T,
      typename F = std::decay_t<T>,
      typename = std::enable_if_t<!std::is_same_v<F, LoomFunction> && std::is_invocable_r_v<R, F&, Args...>>>
  LoomFunction(T&& value) {
    if constexpr (kNullable<F> && !std::is_function_v<std::remove_reference_t<T>>) {
      if (value == nullptr) {
        return;
      }
    }
    if constexpr (kInline<F>) {
      ::new (static_cast<void*>(storage_.bytes)) F(std::forward<T>(value));
    } else {
      storage_.heap = new F(std::forward<T>(value));
    }
    call_ = &call<F>;
    if constexpr (!(kInline<F> && std::is_trivially_copyable_v<F>)) {
      manage_ = &manage<F>;
    }
  }

  LoomFunction(const LoomFunction& other) {
    if (other.manage_ != nullptr) {
      other.manage_(Operation::Copy, storage_, const_cast<Storage*>(&other.storage_));
    } else {
      storage_ = other.storage_;
    }
    call_ = other.call_;
    manage_ = other.manage_;
  }

  LoomFunction(LoomFunction&& other) noexcept {
    take(other);
  }

  LoomFunction& operator=(const LoomFunction& other) {
    LoomFunction copy(other);
    return *this = std::move(copy);
  }

  LoomFunction& operator=(LoomFunction&& other) noexcept {
    if (this != &other) {
      // The old callable goes last: its destructor may reach back here.
      LoomFunction old(std::move(*this));
      take(other);
    }
    return *this;
  }

  LoomFunction& operator=(std::nullptr_t) noexcept {
    LoomFunction old(std::move(*this));
    return *this;
  }

  ~LoomFunction() {
    if (manage_ != nullptr) {
      manage_(Operation::Destroy, storage_, nullptr);
    }
  }

  R operator()(Args... args) const {
    if (call_ == nullptr) {
      throw std::bad_function_call();
    }
    return call_(storage_, std::forward<Args>(args)...);
  }

  explicit operator bool() const noexcept {
    return call_ != nullptr;
  }

  void swap(LoomFunction& other) noexcept {
    std::swap(*this, other);
  }

  friend bool operator==(const LoomFunction& value, std::nullptr_t) noexcept {
    return value.call_ == nullptr;
  }

 private:
  void take(LoomFunction& other) noexcept {
    if (other.manage_ != nullptr) {
      other.manage_(Operation::Move, storage_, &other.storage_);
    } else {
      storage_ = other.storage_;
    }
    call_ = std::exchange(other.call_, nullptr);
    manage_ = std::exchange(other.manage_, nullptr);
  }

  Storage storage_{};
  Call call_{nullptr};
  Manage manage_{nullptr};
};

} // namespace facebook::react
