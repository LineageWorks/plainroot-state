#ifndef PLAINROOT_STATE_INTERNAL_HPP
#define PLAINROOT_STATE_INTERNAL_HPP

#include <plainroot/state/state.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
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
  uint32_t maximum_subscriptions =
      PLAINROOT_STATE_DEFAULT_MAX_SUBSCRIPTIONS;
  uint32_t maximum_pending_batches =
      PLAINROOT_STATE_DEFAULT_MAX_PENDING_BATCHES;
};

struct StoreData;

struct BatchData {
  std::weak_ptr<StoreData> store;
  std::shared_ptr<const SnapshotData> before;
  std::shared_ptr<const SnapshotData> after;
  std::vector<plainroot_state_key_v1> changed_keys;
};

struct SubscriptionData {
  std::vector<uint32_t> key_indexes;
  plainroot_state_selector_fn_v1 selector = nullptr;
  plainroot_state_filter_fn_v1 filter = nullptr;
  plainroot_state_reaction_fn_v1 reaction = nullptr;
  void *context = nullptr;
  plainroot_state_context_destroy_fn_v1 destroy_context = nullptr;
  std::atomic<bool> active{true};
  std::atomic<bool> disabled{false};
  bool callback_running = false;
  bool context_destroyed = false;
};

struct PendingBatch {
  plainroot_state_change_batch *batch = nullptr;
  std::vector<std::shared_ptr<SubscriptionData>> targets;

  PendingBatch() = default;
  PendingBatch(const PendingBatch &) = delete;
  PendingBatch &operator=(const PendingBatch &) = delete;
  PendingBatch(PendingBatch &&other) noexcept;
  PendingBatch &operator=(PendingBatch &&other) noexcept;
  ~PendingBatch();
};

struct WakeupHook {
  plainroot_state_wakeup_fn_v1 callback = nullptr;
  void *context = nullptr;
  std::mutex mutex;
  std::condition_variable idle;
  size_t active_calls = 0;
};

struct StoreData {
  std::shared_ptr<const Schema> schema;
  mutable std::mutex mutex;
  std::shared_ptr<const SnapshotData> current;
  Limits limits;
  std::thread::id dispatcher_owner;
  std::vector<std::shared_ptr<SubscriptionData>> subscriptions;
  std::deque<PendingBatch> notifications;
  std::shared_ptr<WakeupHook> wakeup;
  bool dispatching = false;
  bool closed = false;
};

struct TransactionData {
  std::shared_ptr<StoreData> store;
  std::shared_ptr<const SnapshotData> base;
  std::vector<std::optional<Cell>> edits;
  bool sealed = false;
  bool consumed = false;
};

bool valid_utf8(std::string_view text) noexcept;
bool valid_value_type(plainroot_state_value_type_v1 type) noexcept;
bool equal_cell(const Cell &left, const Cell &right) noexcept;
bool snapshot_fits(const SnapshotData &snapshot, uint64_t maximum) noexcept;
bool transaction_fits_with(const TransactionData &transaction,
                           uint32_t replacement_index,
                           const Cell &replacement,
                           uint64_t maximum) noexcept;
plainroot_state_result_v1 validate_key(
    const Schema &schema, plainroot_state_key_v1 key) noexcept;
plainroot_state_result_v1 make_cell(
    const plainroot_state_value_v1 &input, uint32_t maximum_text_bytes,
    Cell &output);
void write_value(const Cell &cell, plainroot_state_value_v1 &output) noexcept;
bool on_dispatcher_thread(const StoreData &store) noexcept;
bool update_callback_blocks(const StoreData *store,
                            const TransactionData *draft = nullptr) noexcept;
bool update_callback_active(const StoreData *store) noexcept;
plainroot_state_result_v1 invoke_wakeup(
    const std::shared_ptr<WakeupHook> &hook) noexcept;
bool destroy_subscription_context(SubscriptionData &subscription) noexcept;

struct UpdateFrame {
  const StoreData *store = nullptr;
  const TransactionData *draft = nullptr;
  UpdateFrame *previous = nullptr;
};
extern thread_local UpdateFrame *active_update_frame;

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

struct plainroot_state_change_batch {
  std::atomic<uint64_t> references{1};
  std::shared_ptr<const plainroot::state::detail::BatchData> data;
};

struct plainroot_state_subscription {
  std::atomic<uint64_t> references{1};
  std::shared_ptr<plainroot::state::detail::StoreData> store;
  std::shared_ptr<plainroot::state::detail::SubscriptionData> data;
};

#endif
