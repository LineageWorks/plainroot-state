#ifndef PLAINROOT_STATE_INTERNAL_HPP
#define PLAINROOT_STATE_INTERNAL_HPP

#include <plainroot/state/state.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace plainroot::state::detail {

using Cell = std::variant<std::monostate, bool, int64_t, uint64_t, double,
                          std::string>;

struct KeyInfo {
  std::string name;
  plainroot_state_value_type_v1 type;
};

struct Schema {
  uint64_t id = 0;
  std::vector<KeyInfo> keys;
  std::unordered_map<std::string, uint32_t> indexes;
};

struct SnapshotData {
  std::shared_ptr<const Schema> schema;
  uint64_t revision = 0;
  std::vector<Cell> values;
};

struct Limits {
  uint32_t maximum_keys = PLAINROOT_STATE_DEFAULT_MAX_KEYS;
  uint32_t maximum_text_bytes = PLAINROOT_STATE_DEFAULT_MAX_TEXT_BYTES;
  uint64_t maximum_snapshot_bytes =
      PLAINROOT_STATE_DEFAULT_MAX_SNAPSHOT_BYTES;
};

struct StoreData {
  std::shared_ptr<const Schema> schema;
  mutable std::mutex mutex;
  std::shared_ptr<const SnapshotData> current;
  Limits limits;
  bool closed = false;
};

struct TransactionData {
  std::shared_ptr<StoreData> store;
  std::shared_ptr<const SnapshotData> base;
  std::vector<std::optional<Cell>> edits;
  bool consumed = false;
};

bool valid_utf8(std::string_view text) noexcept;
bool valid_value_type(plainroot_state_value_type_v1 type) noexcept;
bool equal_cell(const Cell& left, const Cell& right) noexcept;
bool snapshot_fits(const SnapshotData& snapshot, uint64_t maximum) noexcept;
bool transaction_fits_with(const TransactionData& transaction, uint32_t index,
                           const Cell& replacement,
                           uint64_t maximum) noexcept;
plainroot_state_result_v1 validate_key(
    const Schema& schema, plainroot_state_key_v1 key) noexcept;
plainroot_state_result_v1 make_cell(
    const plainroot_state_value_v1& input, uint32_t maximum_text_bytes,
    Cell& output);
void write_value(const Cell& cell, plainroot_state_value_v1& output) noexcept;

}  // namespace plainroot::state::detail

struct plainroot_state_store {
  std::atomic<uint64_t> references{1};
  std::shared_ptr<plainroot::state::detail::StoreData> data;
};

struct plainroot_state_snapshot {
  std::atomic<uint64_t> references{1};
  std::shared_ptr<plainroot::state::detail::StoreData> store;
  std::shared_ptr<const plainroot::state::detail::SnapshotData> data;
};

struct plainroot_state_transaction {
  std::unique_ptr<plainroot::state::detail::TransactionData> data;
};

#endif
