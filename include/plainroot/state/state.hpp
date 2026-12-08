/**
 * @file
 * @brief C++ handles and typed wrappers for state values and subscriptions.
 *
 * The move-only wrappers manage C handles. Keys retain their declared type
 * and store schema identity. A failed optimistic update can be retried using
 * a new snapshot and draft.
 */

#ifndef PLAINROOT_STATE_STATE_HPP
#define PLAINROOT_STATE_STATE_HPP

#include <plainroot/state/state.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace plainroot::state {

using Result = plainroot_state_result_v1;
using ValueType = plainroot_state_value_type_v1;

struct KeyDefinition {
  std::string_view name;
  ValueType type = PLAINROOT_STATE_VALUE_BOOL;
};

struct StoreOptions {
  uint32_t maximum_keys = 0;
  uint32_t maximum_text_bytes = 0;
  uint64_t maximum_snapshot_bytes = 0;
  uint32_t maximum_subscriptions = 0;
  uint32_t maximum_pending_batches = 0;
};

class Snapshot;
class Transaction;
class ChangeBatchView;
class Subscription;
struct UpdateCallbacks;
struct SubscriptionOptions;

template <typename T>
class Key {
 public:
  Key() = default;
  bool valid() const noexcept { return key_.schema_id != 0; }

 private:
  explicit Key(plainroot_state_key_v1 key) : key_(key) {}
  plainroot_state_key_v1 key_{};
  friend class Store;
  friend class Snapshot;
  friend class Transaction;
  friend class AnyKey;
};

namespace detail {

template <typename T>
inline constexpr ValueType value_type_v = PLAINROOT_STATE_VALUE_BOOL;

template <>
inline constexpr ValueType value_type_v<bool> = PLAINROOT_STATE_VALUE_BOOL;
template <>
inline constexpr ValueType value_type_v<int64_t> = PLAINROOT_STATE_VALUE_I64;
template <>
inline constexpr ValueType value_type_v<uint64_t> = PLAINROOT_STATE_VALUE_U64;
template <>
inline constexpr ValueType value_type_v<double> = PLAINROOT_STATE_VALUE_F64;
template <>
inline constexpr ValueType value_type_v<std::string> = PLAINROOT_STATE_VALUE_TEXT;

template <typename T>
inline constexpr bool supported_type_v =
    std::is_same_v<T, bool> || std::is_same_v<T, int64_t> ||
    std::is_same_v<T, uint64_t> || std::is_same_v<T, double> ||
    std::is_same_v<T, std::string>;

inline plainroot_state_value_v1 make_value(bool value) noexcept {
  plainroot_state_value_v1 result{};
  result.struct_size = sizeof(result);
  result.type = PLAINROOT_STATE_VALUE_BOOL;
  result.as.boolean = value ? 1 : 0;
  return result;
}

inline plainroot_state_value_v1 make_value(int64_t value) noexcept {
  plainroot_state_value_v1 result{};
  result.struct_size = sizeof(result);
  result.type = PLAINROOT_STATE_VALUE_I64;
  result.as.i64 = value;
  return result;
}

inline plainroot_state_value_v1 make_value(uint64_t value) noexcept {
  plainroot_state_value_v1 result{};
  result.struct_size = sizeof(result);
  result.type = PLAINROOT_STATE_VALUE_U64;
  result.as.u64 = value;
  return result;
}

inline plainroot_state_value_v1 make_value(double value) noexcept {
  plainroot_state_value_v1 result{};
  result.struct_size = sizeof(result);
  result.type = PLAINROOT_STATE_VALUE_F64;
  result.as.f64 = value;
  return result;
}

inline plainroot_state_value_v1 make_value(std::string_view value) noexcept {
  plainroot_state_value_v1 result{};
  result.struct_size = sizeof(result);
  result.type = PLAINROOT_STATE_VALUE_TEXT;
  result.as.text.data = value.data();
  result.as.text.size = value.size();
  return result;
}

template <typename T>
Result read_value(const plainroot_state_value_v1& value, T& output) {
  if constexpr (std::is_same_v<T, bool>) {
    if (value.type != PLAINROOT_STATE_VALUE_BOOL)
      return PLAINROOT_STATE_TYPE_MISMATCH;
    output = value.as.boolean != 0;
  } else if constexpr (std::is_same_v<T, int64_t>) {
    if (value.type != PLAINROOT_STATE_VALUE_I64)
      return PLAINROOT_STATE_TYPE_MISMATCH;
    output = value.as.i64;
  } else if constexpr (std::is_same_v<T, uint64_t>) {
    if (value.type != PLAINROOT_STATE_VALUE_U64)
      return PLAINROOT_STATE_TYPE_MISMATCH;
    output = value.as.u64;
  } else if constexpr (std::is_same_v<T, double>) {
    if (value.type != PLAINROOT_STATE_VALUE_F64)
      return PLAINROOT_STATE_TYPE_MISMATCH;
    output = value.as.f64;
  } else if constexpr (std::is_same_v<T, std::string>) {
    if (value.type != PLAINROOT_STATE_VALUE_TEXT)
      return PLAINROOT_STATE_TYPE_MISMATCH;
    output.assign(value.as.text.data, value.as.text.size);
  } else {
    static_assert(supported_type_v<T>, "unsupported Plainroot state value type");
  }
  return PLAINROOT_STATE_OK;
}

}  // namespace detail

class Snapshot;
class Transaction;

class Store {
 public:
  Store() = default;
  ~Store() { reset(); }
  Store(const Store&) = delete;
  Store& operator=(const Store&) = delete;

  Store(Store&& other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}

  Store& operator=(Store&& other) noexcept {
    if (this != &other) {
      reset();
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  static Result create(std::vector<KeyDefinition> definitions, Store& output,
                       StoreOptions options = {}) {
    std::vector<plainroot_state_key_definition_v1> native;
    native.reserve(definitions.size());
    for (const auto& definition : definitions) {
      plainroot_state_key_definition_v1 item{};
      item.struct_size = sizeof(item);
      item.name = definition.name.data();
      item.name_size = definition.name.size();
      item.type = definition.type;
      native.push_back(item);
    }
    plainroot_state_store_options_v1 native_options{};
    native_options.struct_size = sizeof(native_options);
    native_options.maximum_keys = options.maximum_keys;
    native_options.maximum_text_bytes = options.maximum_text_bytes;
    native_options.maximum_snapshot_bytes = options.maximum_snapshot_bytes;
    native_options.maximum_subscriptions = options.maximum_subscriptions;
    native_options.maximum_pending_batches = options.maximum_pending_batches;
    plainroot_state_store* handle = nullptr;
    const Result result = plainroot_state_store_create_v1(
        native.data(), native.size(), &native_options, &handle);
    if (result == PLAINROOT_STATE_OK) {
      output.reset();
      output.handle_ = handle;
    }
    return result;
  }

  bool valid() const noexcept { return handle_ != nullptr; }

  Result retain(Store& output) const noexcept {
    if (handle_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
    if (this == &output) return PLAINROOT_STATE_OK;
    const Result result = plainroot_state_store_retain_v1(handle_);
    if (result == PLAINROOT_STATE_OK) {
      output.reset();
      output.handle_ = handle_;
    }
    return result;
  }

  Result close() noexcept {
    return handle_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_store_close_v1(handle_);
  }

  template <typename T>
  Result key(std::string_view name, Key<T>& output) const {
    static_assert(detail::supported_type_v<T>,
                  "unsupported Plainroot state value type");
    if (handle_ == nullptr || name.empty())
      return PLAINROOT_STATE_INVALID_ARGUMENT;
    plainroot_state_key_v1 native{};
    const Result result = plainroot_state_store_get_key_v1(
        handle_, name.data(), name.size(), &native);
    if (result != PLAINROOT_STATE_OK) return result;
    if (native.type != detail::value_type_v<T>)
      return PLAINROOT_STATE_TYPE_MISMATCH;
    output = Key<T>(native);
    return PLAINROOT_STATE_OK;
  }

  Result snapshot(Snapshot& output) const;
  Result update(const UpdateCallbacks& callbacks, uint64_t& revision) const;
  Result set_wakeup(plainroot_state_wakeup_fn_v1 callback,
                    void* context = nullptr) const noexcept {
    return handle_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_store_set_wakeup_v1(handle_, callback, context);
  }
  Result subscribe(SubscriptionOptions options,
                   Subscription& output) const;
  Result subscribe_and_snapshot(SubscriptionOptions options,
                               Subscription& output,
                               Snapshot& snapshot) const;
  Result dispatch(uint32_t maximum_batches,
                  plainroot_state_dispatch_report_v1& report) const noexcept {
    return handle_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_store_dispatch_v1(handle_, maximum_batches,
                                            &report);
  }
  Result discard_notifications(uint32_t& discarded_batches) const noexcept {
    return handle_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_store_discard_notifications_v1(
              handle_, &discarded_batches);
  }

 private:
  void reset() noexcept {
    plainroot_state_store_release_v1(handle_);
    handle_ = nullptr;
  }

  plainroot_state_store* handle_ = nullptr;
  friend class Snapshot;
  friend class Transaction;
  friend class Subscription;
};

class Snapshot {
 public:
  Snapshot() = default;
  ~Snapshot() { reset(); }
  Snapshot(const Snapshot&) = delete;
  Snapshot& operator=(const Snapshot&) = delete;

  Snapshot(Snapshot&& other) noexcept
      : handle_(other.owns_handle_
                    ? std::exchange(other.handle_, nullptr)
                    : nullptr) {}

  Snapshot& operator=(Snapshot&& other) noexcept {
    if (this != &other) {
      reset();
      if (other.owns_handle_)
        handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  bool valid() const noexcept { return handle_ != nullptr; }

  Result retain(Snapshot& output) const noexcept {
    if (handle_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
    if (this == &output) return PLAINROOT_STATE_OK;
    const Result result = plainroot_state_snapshot_retain_v1(handle_);
    if (result == PLAINROOT_STATE_OK) {
      output.reset();
      output.handle_ = handle_;
      output.owns_handle_ = true;
    }
    return result;
  }

  Result revision(uint64_t& output) const noexcept {
    return handle_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_snapshot_revision_v1(handle_, &output);
  }

  template <typename T>
  Result get(const Key<T>& key, std::optional<T>& output) const {
    static_assert(detail::supported_type_v<T>,
                  "unsupported Plainroot state value type");
    if (handle_ == nullptr || !key.valid())
      return PLAINROOT_STATE_INVALID_ARGUMENT;
    plainroot_state_value_v1 value{};
    value.struct_size = sizeof(value);
    const Result result =
        plainroot_state_snapshot_get_v1(handle_, key.key_, &value);
    if (result == PLAINROOT_STATE_NOT_SET) {
      output.reset();
      return result;
    }
    if (result != PLAINROOT_STATE_OK) return result;
    T copied{};
    const Result copy_result = detail::read_value(value, copied);
    if (copy_result == PLAINROOT_STATE_OK) output = std::move(copied);
    return copy_result;
  }

  Result begin(Transaction& output) const;

 private:
  explicit Snapshot(plainroot_state_snapshot* handle, bool owns_handle = true)
      : handle_(handle), owns_handle_(owns_handle) {}

  void reset() noexcept {
    if (owns_handle_) plainroot_state_snapshot_release_v1(handle_);
    handle_ = nullptr;
    owns_handle_ = true;
  }

  plainroot_state_snapshot* handle_ = nullptr;
  bool owns_handle_ = true;
  friend class Store;
  friend class Transaction;
  friend class ChangeBatchView;
};

class Transaction {
 public:
  Transaction() = default;
  ~Transaction() { reset(); }
  Transaction(const Transaction&) = delete;
  Transaction& operator=(const Transaction&) = delete;

  Transaction(Transaction&& other) noexcept
      : handle_(other.owns_handle_
                    ? std::exchange(other.handle_, nullptr)
                    : nullptr) {}

  Transaction& operator=(Transaction&& other) noexcept {
    if (this != &other) {
      reset();
      if (other.owns_handle_)
        handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  bool valid() const noexcept { return handle_ != nullptr; }

  template <typename T>
  Result set(const Key<T>& key, const T& value) {
    static_assert(detail::supported_type_v<T>,
                  "unsupported Plainroot state value type");
    auto native = detail::make_value(value);
    return handle_ == nullptr || !key.valid()
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_transaction_set_v1(handle_, key.key_, &native);
  }

  Result set_text(const Key<std::string>& key, std::string_view value) {
    const auto native = detail::make_value(value);
    return handle_ == nullptr || !key.valid()
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_transaction_set_v1(handle_, key.key_, &native);
  }

  template <typename T>
  Result get(const Key<T>& key, std::optional<T>& output) const {
    static_assert(detail::supported_type_v<T>,
                  "unsupported Plainroot state value type");
    if (handle_ == nullptr || !key.valid())
      return PLAINROOT_STATE_INVALID_ARGUMENT;
    plainroot_state_value_v1 value{};
    value.struct_size = sizeof(value);
    const Result result =
        plainroot_state_transaction_get_v1(handle_, key.key_, &value);
    if (result == PLAINROOT_STATE_NOT_SET) {
      output.reset();
      return result;
    }
    if (result != PLAINROOT_STATE_OK) return result;
    T copied{};
    const Result copy_result = detail::read_value(value, copied);
    if (copy_result == PLAINROOT_STATE_OK) output = std::move(copied);
    return copy_result;
  }

  template <typename T>
  Result unset(const Key<T>& key) noexcept {
    static_assert(detail::supported_type_v<T>,
                  "unsupported Plainroot state value type");
    return handle_ == nullptr || !key.valid()
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_transaction_unset_v1(handle_, key.key_);
  }

  Result commit(uint64_t& revision) noexcept {
    if (handle_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
    const Result result =
        plainroot_state_transaction_commit_v1(handle_, &revision);
    return result;
  }

  Result abort() noexcept {
    return handle_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_transaction_abort_v1(handle_);
  }

 private:
  explicit Transaction(plainroot_state_transaction* handle,
                       bool owns_handle = true)
      : handle_(handle), owns_handle_(owns_handle) {}

  void reset() noexcept {
    if (owns_handle_) plainroot_state_transaction_release_v1(handle_);
    handle_ = nullptr;
    owns_handle_ = true;
  }

  plainroot_state_transaction* handle_ = nullptr;
  bool owns_handle_ = true;
  friend class Snapshot;
  friend class Store;
};

struct UpdateCallbacks {
  std::function<Result(const Snapshot&, Transaction&)> transform;
  std::function<Result(Transaction&)> normalize;
  std::function<Result(const Transaction&)> check;
};

class AnyKey {
 public:
  AnyKey() = default;

  template <typename T>
  AnyKey(const Key<T>& key) : key_(key.key_) {}

  bool valid() const noexcept { return key_.schema_id != 0; }
  plainroot_state_value_type_v1 type() const noexcept { return key_.type; }
  uint32_t index() const noexcept { return key_.index; }
  uint64_t schema_id() const noexcept { return key_.schema_id; }

  template <typename T>
  bool matches(const Key<T>& key) const noexcept {
    return key_.schema_id == key.key_.schema_id &&
           key_.index == key.key_.index && key_.type == key.key_.type;
  }

  friend bool operator==(const AnyKey& left, const AnyKey& right) noexcept {
    return left.key_.schema_id == right.key_.schema_id &&
           left.key_.index == right.key_.index &&
           left.key_.type == right.key_.type;
  }

 private:
  plainroot_state_key_v1 key_{};
  friend class Store;
  friend class ChangeBatchView;
};

class ChangeBatchView {
 public:
  explicit ChangeBatchView(const plainroot_state_change_batch* batch)
      : batch_(batch) {}

  ChangeBatchView(const ChangeBatchView&) = delete;
  ChangeBatchView& operator=(const ChangeBatchView&) = delete;

  Result revision(uint64_t& output) const noexcept {
    return batch_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_change_batch_revision_v1(batch_, &output);
  }

  Result key_count(size_t& output) const noexcept {
    return batch_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_change_batch_key_count_v1(batch_, &output);
  }

  Result key(size_t index, AnyKey& output) const noexcept {
    if (batch_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
    return plainroot_state_change_batch_key_v1(batch_, index, &output.key_);
  }

  Result before_snapshot(Snapshot& output) const noexcept {
    if (batch_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
    plainroot_state_snapshot* handle = nullptr;
    const Result result =
        plainroot_state_change_batch_before_snapshot_v1(batch_, &handle);
    if (result == PLAINROOT_STATE_OK) {
      output.reset();
      output.handle_ = handle;
      output.owns_handle_ = true;
    }
    return result;
  }

  Result after_snapshot(Snapshot& output) const noexcept {
    if (batch_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
    plainroot_state_snapshot* handle = nullptr;
    const Result result =
        plainroot_state_change_batch_after_snapshot_v1(batch_, &handle);
    if (result == PLAINROOT_STATE_OK) {
      output.reset();
      output.handle_ = handle;
      output.owns_handle_ = true;
    }
    return result;
  }

 private:
  const plainroot_state_change_batch* batch_ = nullptr;
  friend class Store;
};

struct SubscriptionOptions {
  std::vector<AnyKey> keys;
  std::function<Result(const ChangeBatchView&, bool&)> selector;
  std::function<Result(const ChangeBatchView&, bool&)> filter;
  std::function<Result(const ChangeBatchView&)> reaction;
};

class Subscription {
 public:
  Subscription() = default;
  ~Subscription() { reset(); }
  Subscription(const Subscription&) = delete;
  Subscription& operator=(const Subscription&) = delete;
  Subscription(Subscription&& other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}
  Subscription& operator=(Subscription&& other) noexcept {
    if (this != &other) {
      reset();
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  bool valid() const noexcept { return handle_ != nullptr; }
  // Releasing this handle does not unsubscribe; call unsubscribe on the store's
  // dispatcher thread before dropping the handle or releasing the store.
  Result unsubscribe(const Store& store) noexcept;

 private:
  void reset() noexcept {
    plainroot_state_subscription_release_v1(handle_);
    handle_ = nullptr;
  }
  plainroot_state_subscription* handle_ = nullptr;
  friend class Store;
};

inline Result Store::update(const UpdateCallbacks& callbacks,
                            uint64_t& revision) const {
  if (handle_ == nullptr || !callbacks.transform)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  struct Context {
    const UpdateCallbacks* callbacks;
  } context{&callbacks};
  const auto transform = +[](
      const plainroot_state_snapshot* base,
      plainroot_state_transaction* draft, void* opaque) -> Result {
    const auto& functions = *static_cast<Context*>(opaque)->callbacks;
    try {
      Snapshot snapshot(const_cast<plainroot_state_snapshot*>(base), false);
      Transaction transaction(draft, false);
      return functions.transform(snapshot, transaction);
    } catch (...) {
      return PLAINROOT_STATE_CALLBACK_FAILED;
    }
  };
  const auto normalize = +[](plainroot_state_transaction* draft,
                             void* opaque) -> Result {
    const auto& function = static_cast<Context*>(opaque)->callbacks->normalize;
    if (!function) return PLAINROOT_STATE_OK;
    try {
      Transaction transaction(draft, false);
      return function(transaction);
    } catch (...) {
      return PLAINROOT_STATE_CALLBACK_FAILED;
    }
  };
  const auto check = +[](const plainroot_state_transaction* draft,
                         void* opaque) -> Result {
    const auto& function = static_cast<Context*>(opaque)->callbacks->check;
    if (!function) return PLAINROOT_STATE_OK;
    try {
      Transaction transaction(
          const_cast<plainroot_state_transaction*>(draft), false);
      return function(transaction);
    } catch (...) {
      return PLAINROOT_STATE_CALLBACK_FAILED;
    }
  };
  return plainroot_state_store_update_v1(
      handle_, transform, normalize, check, &context, &revision);
}

inline Result Subscription::unsubscribe(const Store& store) noexcept {
  if (handle_ == nullptr || store.handle_ == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  return plainroot_state_subscription_unsubscribe_v1(store.handle_, handle_);
}

namespace detail {

struct SubscriptionContext {
  SubscriptionOptions options;
};

inline Result invoke_selector(const plainroot_state_change_batch* batch,
                              uint8_t* selected, void* opaque) noexcept {
  auto& function = static_cast<SubscriptionContext*>(opaque)->options.selector;
  if (!function) return PLAINROOT_STATE_OK;
  bool result = true;
  try {
    ChangeBatchView view(batch);
    const auto status = function(view, result);
    *selected = result ? 1 : 0;
    return status;
  } catch (...) {
    return PLAINROOT_STATE_CALLBACK_FAILED;
  }
}

inline Result invoke_filter(const plainroot_state_change_batch* batch,
                            uint8_t* accepted, void* opaque) noexcept {
  auto& function = static_cast<SubscriptionContext*>(opaque)->options.filter;
  if (!function) return PLAINROOT_STATE_OK;
  bool result = true;
  try {
    ChangeBatchView view(batch);
    const auto status = function(view, result);
    *accepted = result ? 1 : 0;
    return status;
  } catch (...) {
    return PLAINROOT_STATE_CALLBACK_FAILED;
  }
}

inline Result invoke_reaction(const plainroot_state_change_batch* batch,
                              void* opaque) noexcept {
  auto& function = static_cast<SubscriptionContext*>(opaque)->options.reaction;
  try {
    ChangeBatchView view(batch);
    return function(view);
  } catch (...) {
    return PLAINROOT_STATE_CALLBACK_FAILED;
  }
}

inline void destroy_subscription_context(void* opaque) {
  delete static_cast<SubscriptionContext*>(opaque);
}

}  // namespace detail

inline Result Store::subscribe(SubscriptionOptions options,
                               Subscription& output) const {
  if (handle_ == nullptr || !options.reaction)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  std::vector<plainroot_state_key_v1> keys;
  try {
    keys.reserve(options.keys.size());
    for (const auto& key : options.keys) {
      if (!key.valid()) return PLAINROOT_STATE_INVALID_ARGUMENT;
      keys.push_back(key.key_);
    }
  } catch (...) {
    return PLAINROOT_STATE_OUT_OF_MEMORY;
  }
  auto* context = new (std::nothrow) detail::SubscriptionContext{
      std::move(options)};
  if (context == nullptr) return PLAINROOT_STATE_OUT_OF_MEMORY;
  plainroot_state_subscription_options_v1 native{};
  native.struct_size = sizeof(native);
  native.keys = keys.data();
  native.key_count = keys.size();
  native.selector = context->options.selector ? detail::invoke_selector : nullptr;
  native.filter = context->options.filter ? detail::invoke_filter : nullptr;
  native.reaction = detail::invoke_reaction;
  native.context = context;
  native.destroy_context = detail::destroy_subscription_context;
  plainroot_state_subscription* handle = nullptr;
  const Result result =
      plainroot_state_store_subscribe_v1(handle_, &native, &handle);
  if (result != PLAINROOT_STATE_OK) {
    delete context;
    return result;
  }
  output.reset();
  output.handle_ = handle;
  return PLAINROOT_STATE_OK;
}

inline Result Store::subscribe_and_snapshot(SubscriptionOptions options,
                                            Subscription& output,
                                            Snapshot& snapshot) const {
  if (handle_ == nullptr || !options.reaction)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  std::vector<plainroot_state_key_v1> keys;
  try {
    keys.reserve(options.keys.size());
    for (const auto& key : options.keys) {
      if (!key.valid()) return PLAINROOT_STATE_INVALID_ARGUMENT;
      keys.push_back(key.key_);
    }
  } catch (...) {
    return PLAINROOT_STATE_OUT_OF_MEMORY;
  }
  auto* context = new (std::nothrow) detail::SubscriptionContext{
      std::move(options)};
  if (context == nullptr) return PLAINROOT_STATE_OUT_OF_MEMORY;
  plainroot_state_subscription_options_v1 native{};
  native.struct_size = sizeof(native);
  native.keys = keys.data();
  native.key_count = keys.size();
  native.selector = context->options.selector ? detail::invoke_selector : nullptr;
  native.filter = context->options.filter ? detail::invoke_filter : nullptr;
  native.reaction = detail::invoke_reaction;
  native.context = context;
  native.destroy_context = detail::destroy_subscription_context;
  plainroot_state_subscription* subscription = nullptr;
  plainroot_state_snapshot* initial = nullptr;
  const Result result = plainroot_state_store_subscribe_and_snapshot_v1(
      handle_, &native, &subscription, &initial);
  if (result != PLAINROOT_STATE_OK) {
    delete context;
    return result;
  }
  output.reset();
  output.handle_ = subscription;
  snapshot.reset();
  snapshot.handle_ = initial;
  snapshot.owns_handle_ = true;
  return PLAINROOT_STATE_OK;
}

inline Result Store::snapshot(Snapshot& output) const {
  if (handle_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
  plainroot_state_snapshot* snapshot = nullptr;
  const Result result =
      plainroot_state_store_acquire_snapshot_v1(handle_, &snapshot);
  if (result == PLAINROOT_STATE_OK) {
    output.reset();
    output.handle_ = snapshot;
  }
  return result;
}

inline Result Snapshot::begin(Transaction& output) const {
  if (handle_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
  plainroot_state_transaction* transaction = nullptr;
  const Result result =
      plainroot_state_transaction_begin_v1(handle_, &transaction);
  if (result == PLAINROOT_STATE_OK) {
    output.reset();
    output.handle_ = transaction;
  }
  return result;
}

}  // namespace plainroot::state

#endif
