#include "internal.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <utility>
#include <vector>

namespace {

template <typename Function>
plainroot_state_result_v1 guarded(Function&& function) noexcept {
  try {
    return function();
  } catch (const std::bad_alloc&) {
    return PLAINROOT_STATE_OUT_OF_MEMORY;
  } catch (...) {
    return PLAINROOT_STATE_INTERNAL_ERROR;
  }
}

bool intersects(const std::vector<uint32_t>& interests,
                const std::vector<plainroot_state_key_v1>& changed) noexcept {
  size_t interest_index = 0;
  size_t changed_index = 0;
  while (interest_index < interests.size() && changed_index < changed.size()) {
    const uint32_t interest = interests[interest_index];
    const uint32_t changed_key = changed[changed_index].index;
    if (interest == changed_key) return true;
    if (interest < changed_key)
      ++interest_index;
    else
      ++changed_index;
  }
  return false;
}

}  // namespace

extern "C" {

plainroot_state_result_v1 plainroot_state_transaction_begin_v1(
    const plainroot_state_snapshot* snapshot,
    plainroot_state_transaction** output) {
  if (snapshot == nullptr || output == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *output = nullptr;
  if (snapshot->store == nullptr) return PLAINROOT_STATE_CLOSED;
  return guarded([&]() -> plainroot_state_result_v1 {
    auto data = std::make_unique<plainroot::state::detail::TransactionData>();
    data->store = snapshot->store;
    data->base = snapshot->data;
    data->edits.resize(snapshot->data->values.size());
    auto handle = std::make_unique<plainroot_state_transaction>();
    handle->data = std::move(data);
    *output = handle.release();
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_transaction_set_v1(
    plainroot_state_transaction* transaction, plainroot_state_key_v1 key,
    const plainroot_state_value_v1* value) {
  if (transaction == nullptr || transaction->data == nullptr || value == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (transaction->data->consumed) return PLAINROOT_STATE_ALREADY_CONSUMED;
  if (transaction->data->sealed) return PLAINROOT_STATE_SEALED;
  if (plainroot::state::detail::update_callback_blocks(
          transaction->data->store.get(), transaction->data.get()))
    return PLAINROOT_STATE_REENTRANT_OPERATION;
  if (value->struct_size < sizeof(plainroot_state_value_v1))
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  const auto key_result = plainroot::state::detail::validate_key(
      *transaction->data->base->schema, key);
  if (key_result != PLAINROOT_STATE_OK) return key_result;
  if (value->type != key.type) return PLAINROOT_STATE_TYPE_MISMATCH;
  return guarded([&]() -> plainroot_state_result_v1 {
    plainroot::state::detail::Cell cell;
    const auto value_result = plainroot::state::detail::make_cell(
        *value, transaction->data->store->limits.maximum_text_bytes, cell);
    if (value_result != PLAINROOT_STATE_OK) return value_result;
    if (!plainroot::state::detail::transaction_fits_with(
            *transaction->data, key.index, cell,
            transaction->data->store->limits.maximum_snapshot_bytes))
      return PLAINROOT_STATE_LIMIT_EXCEEDED;
    transaction->data->edits[key.index] = std::move(cell);
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_transaction_unset_v1(
    plainroot_state_transaction* transaction, plainroot_state_key_v1 key) {
  if (transaction == nullptr || transaction->data == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (transaction->data->consumed) return PLAINROOT_STATE_ALREADY_CONSUMED;
  if (transaction->data->sealed) return PLAINROOT_STATE_SEALED;
  if (plainroot::state::detail::update_callback_blocks(
          transaction->data->store.get(), transaction->data.get()))
    return PLAINROOT_STATE_REENTRANT_OPERATION;
  const auto key_result = plainroot::state::detail::validate_key(
      *transaction->data->base->schema, key);
  if (key_result != PLAINROOT_STATE_OK) return key_result;
  transaction->data->edits[key.index] =
      plainroot::state::detail::Cell(std::monostate{});
  return PLAINROOT_STATE_OK;
}

plainroot_state_result_v1 plainroot_state_transaction_get_v1(
    const plainroot_state_transaction* transaction,
    plainroot_state_key_v1 key, plainroot_state_value_v1* output) {
  if (transaction == nullptr || transaction->data == nullptr ||
      output == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (transaction->data->consumed)
    return PLAINROOT_STATE_ALREADY_CONSUMED;
  if (output->struct_size < sizeof(plainroot_state_value_v1))
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  const uint32_t struct_size = output->struct_size;
  *output = {};
  output->struct_size = struct_size;
  const auto key_result = plainroot::state::detail::validate_key(
      *transaction->data->base->schema, key);
  if (key_result != PLAINROOT_STATE_OK) return key_result;
  const auto& edit = transaction->data->edits[key.index];
  if (edit.has_value()) {
    if (std::holds_alternative<std::monostate>(*edit))
      return PLAINROOT_STATE_NOT_SET;
    plainroot::state::detail::write_value(*edit, *output);
    return PLAINROOT_STATE_OK;
  }
  const auto& value = transaction->data->base->values[key.index];
  if (std::holds_alternative<std::monostate>(value))
    return PLAINROOT_STATE_NOT_SET;
  plainroot::state::detail::write_value(value, *output);
  return PLAINROOT_STATE_OK;
}

struct WakeupTicket {
  std::shared_ptr<plainroot::state::detail::WakeupHook> hook;
  bool active = false;

  ~WakeupTicket() {
    if (!active || hook == nullptr) return;
    {
      std::lock_guard lock(hook->mutex);
      --hook->active_calls;
    }
    hook->idle.notify_all();
  }
};

plainroot_state_result_v1 plainroot_state_transaction_commit_v1(
    plainroot_state_transaction* transaction, uint64_t* revision) {
  if (transaction == nullptr || transaction->data == nullptr ||
      revision == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *revision = 0;
  auto& transaction_data = *transaction->data;
  if (transaction_data.consumed) return PLAINROOT_STATE_ALREADY_CONSUMED;
  if (plainroot::state::detail::update_callback_active(
          transaction_data.store.get()))
    return PLAINROOT_STATE_REENTRANT_OPERATION;
  transaction_data.consumed = true;

  return guarded([&]() -> plainroot_state_result_v1 {
    std::vector<plainroot_state_key_v1> changed_keys;
    changed_keys.reserve(transaction_data.edits.size());
    for (size_t index = 0; index < transaction_data.edits.size(); ++index) {
      if (transaction_data.edits[index] &&
          !plainroot::state::detail::equal_cell(
              *transaction_data.edits[index],
              transaction_data.base->values[index])) {
        const auto& key = transaction_data.base->schema->keys[index];
        changed_keys.push_back({transaction_data.base->schema->id,
                                static_cast<uint32_t>(index), key.type});
      }
    }

    if (changed_keys.empty()) {
      std::lock_guard lock(transaction_data.store->mutex);
      if (transaction_data.store->closed) return PLAINROOT_STATE_CLOSED;
      const uint64_t current_revision =
          transaction_data.store->current->revision;
      if (current_revision != transaction_data.base->revision)
        return PLAINROOT_STATE_CONFLICT;
      *revision = current_revision;
      return PLAINROOT_STATE_UNCHANGED;
    }

    auto candidate =
        std::make_shared<plainroot::state::detail::SnapshotData>(
            *transaction_data.base);
    for (size_t index = 0; index < transaction_data.edits.size(); ++index) {
      if (transaction_data.edits[index])
        candidate->values[index] = *transaction_data.edits[index];
    }
    if (!plainroot::state::detail::snapshot_fits(
            *candidate,
            transaction_data.store->limits.maximum_snapshot_bytes))
      return PLAINROOT_STATE_LIMIT_EXCEEDED;

    WakeupTicket wakeup_ticket;
    {
      std::lock_guard lock(transaction_data.store->mutex);
      if (transaction_data.store->closed) return PLAINROOT_STATE_CLOSED;
      const uint64_t current_revision =
          transaction_data.store->current->revision;
      if (current_revision != transaction_data.base->revision)
        return PLAINROOT_STATE_CONFLICT;
      if (current_revision == std::numeric_limits<uint64_t>::max())
        return PLAINROOT_STATE_REVISION_EXHAUSTED;

      candidate->revision = current_revision + 1;
      std::shared_ptr<const plainroot::state::detail::SnapshotData> after =
          candidate;

      std::vector<std::shared_ptr<
          plainroot::state::detail::SubscriptionData>> targets;
      for (const auto& subscription : transaction_data.store->subscriptions) {
        if (subscription->active.load(std::memory_order_acquire) &&
            !subscription->disabled.load(std::memory_order_acquire) &&
            intersects(subscription->key_indexes, changed_keys))
          targets.push_back(subscription);
      }

      if (!targets.empty()) {
        if (transaction_data.store->notifications.size() >=
            transaction_data.store->limits.maximum_pending_batches)
          return PLAINROOT_STATE_LIMIT_EXCEEDED;

        wakeup_ticket.hook = transaction_data.store->wakeup;
        if (wakeup_ticket.hook != nullptr) {
          std::lock_guard wakeup_lock(wakeup_ticket.hook->mutex);
          ++wakeup_ticket.hook->active_calls;
          wakeup_ticket.active = true;
        }

        auto batch_data =
            std::make_shared<plainroot::state::detail::BatchData>();
        batch_data->store = transaction_data.store;
        batch_data->before = transaction_data.store->current;
        batch_data->after = after;
        batch_data->changed_keys = changed_keys;
        auto batch = std::make_unique<plainroot_state_change_batch>();
        batch->data = std::move(batch_data);

        plainroot::state::detail::PendingBatch pending;
        pending.targets = std::move(targets);
        transaction_data.store->notifications.push_back(std::move(pending));
        transaction_data.store->notifications.back().batch = batch.release();
      }

      transaction_data.store->current = std::move(after);
      *revision = candidate->revision;
    }

    if (wakeup_ticket.active) {
      wakeup_ticket.active = false;
      const auto wakeup_result =
          plainroot::state::detail::invoke_wakeup(wakeup_ticket.hook);
      if (wakeup_result != PLAINROOT_STATE_OK)
        return PLAINROOT_STATE_WAKEUP_FAILED;
    }
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_transaction_abort_v1(
    plainroot_state_transaction* transaction) {
  if (transaction == nullptr || transaction->data == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (transaction->data->consumed) return PLAINROOT_STATE_ALREADY_CONSUMED;
  if (plainroot::state::detail::update_callback_active(
          transaction->data->store.get()))
    return PLAINROOT_STATE_REENTRANT_OPERATION;
  transaction->data->consumed = true;
  return PLAINROOT_STATE_OK;
}

void plainroot_state_transaction_release_v1(
    plainroot_state_transaction* transaction) {
  delete transaction;
}

}  // extern "C"
