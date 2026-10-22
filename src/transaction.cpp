#include "internal.hpp"

#include <limits>
#include <new>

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

}  // namespace

extern "C" {

plainroot_state_result_v1 plainroot_state_transaction_begin_v1(
    const plainroot_state_snapshot* snapshot,
    plainroot_state_transaction** output) {
  if (snapshot == nullptr || output == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *output = nullptr;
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
  const auto key_result = plainroot::state::detail::validate_key(
      *transaction->data->base->schema, key);
  if (key_result != PLAINROOT_STATE_OK) return key_result;
  transaction->data->edits[key.index] =
      plainroot::state::detail::Cell(std::monostate{});
  return PLAINROOT_STATE_OK;
}

plainroot_state_result_v1 plainroot_state_transaction_commit_v1(
    plainroot_state_transaction* transaction, uint64_t* revision) {
  if (transaction == nullptr || transaction->data == nullptr ||
      revision == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *revision = 0;
  auto& transaction_data = *transaction->data;
  if (transaction_data.consumed) return PLAINROOT_STATE_ALREADY_CONSUMED;
  transaction_data.consumed = true;

  return guarded([&]() -> plainroot_state_result_v1 {
    bool changed = false;
    for (size_t index = 0; index < transaction_data.edits.size(); ++index) {
      if (transaction_data.edits[index] &&
          !plainroot::state::detail::equal_cell(
              *transaction_data.edits[index],
              transaction_data.base->values[index])) {
        changed = true;
        break;
      }
    }

    std::shared_ptr<plainroot::state::detail::SnapshotData> candidate;
    if (changed) {
      candidate = std::make_shared<plainroot::state::detail::SnapshotData>(
          *transaction_data.base);
      for (size_t index = 0; index < transaction_data.edits.size(); ++index) {
        if (transaction_data.edits[index])
          candidate->values[index] = *transaction_data.edits[index];
      }
      if (!plainroot::state::detail::snapshot_fits(
              *candidate,
              transaction_data.store->limits.maximum_snapshot_bytes))
        return PLAINROOT_STATE_LIMIT_EXCEEDED;
    }

    std::lock_guard lock(transaction_data.store->mutex);
    if (transaction_data.store->closed) return PLAINROOT_STATE_CLOSED;
    const uint64_t current_revision =
        transaction_data.store->current->revision;
    if (current_revision != transaction_data.base->revision)
      return PLAINROOT_STATE_CONFLICT;
    if (!changed) {
      *revision = current_revision;
      return PLAINROOT_STATE_UNCHANGED;
    }
    if (current_revision == std::numeric_limits<uint64_t>::max())
      return PLAINROOT_STATE_REVISION_EXHAUSTED;

    candidate->revision = current_revision + 1;
    transaction_data.store->current = std::move(candidate);
    *revision = current_revision + 1;
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_transaction_abort_v1(
    plainroot_state_transaction* transaction) {
  if (transaction == nullptr || transaction->data == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (transaction->data->consumed) return PLAINROOT_STATE_ALREADY_CONSUMED;
  transaction->data->consumed = true;
  return PLAINROOT_STATE_OK;
}

void plainroot_state_transaction_release_v1(
    plainroot_state_transaction* transaction) {
  delete transaction;
}

}  // extern "C"
