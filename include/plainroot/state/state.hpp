#ifndef PLAINROOT_STATE_STATE_HPP
#define PLAINROOT_STATE_STATE_HPP

#include <plainroot/state/state.h>

#include <cstddef>
#include <cstdint>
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
};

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

 private:
  void reset() noexcept {
    plainroot_state_store_release_v1(handle_);
    handle_ = nullptr;
  }

  plainroot_state_store* handle_ = nullptr;
  friend class Snapshot;
  friend class Transaction;
};

class Snapshot {
 public:
  Snapshot() = default;
  ~Snapshot() { reset(); }
  Snapshot(const Snapshot&) = delete;
  Snapshot& operator=(const Snapshot&) = delete;

  Snapshot(Snapshot&& other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}

  Snapshot& operator=(Snapshot&& other) noexcept {
    if (this != &other) {
      reset();
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  bool valid() const noexcept { return handle_ != nullptr; }

  Result retain(Snapshot& output) const noexcept {
    if (handle_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
    const Result result = plainroot_state_snapshot_retain_v1(handle_);
    if (result == PLAINROOT_STATE_OK) {
      output.reset();
      output.handle_ = handle_;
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
  void reset() noexcept {
    plainroot_state_snapshot_release_v1(handle_);
    handle_ = nullptr;
  }

  plainroot_state_snapshot* handle_ = nullptr;
  friend class Store;
  friend class Transaction;
};

class Transaction {
 public:
  Transaction() = default;
  ~Transaction() { reset(); }
  Transaction(const Transaction&) = delete;
  Transaction& operator=(const Transaction&) = delete;

  Transaction(Transaction&& other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}

  Transaction& operator=(Transaction&& other) noexcept {
    if (this != &other) {
      reset();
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
  void reset() noexcept {
    plainroot_state_transaction_release_v1(handle_);
    handle_ = nullptr;
  }

  plainroot_state_transaction* handle_ = nullptr;
  friend class Snapshot;
};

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
