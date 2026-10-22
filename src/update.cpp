#include "internal.hpp"

#include <new>
#include <utility>

namespace plainroot::state::detail {

thread_local UpdateFrame *active_update_frame = nullptr;

bool update_callback_active(const StoreData *store) noexcept {
  for (auto *frame = active_update_frame; frame != nullptr;
       frame = frame->previous) {
    if (frame->store == store)
      return true;
  }
  return false;
}

bool update_callback_blocks(const StoreData *store,
                            const TransactionData *draft) noexcept {
  for (auto *frame = active_update_frame; frame != nullptr;
       frame = frame->previous) {
    if (frame->store == store && frame->draft != draft)
      return true;
  }
  return false;
}

} // namespace plainroot::state::detail

namespace {

template <typename Function>
plainroot_state_result_v1 guarded(Function &&function) noexcept {
  try {
    return function();
  } catch (const std::bad_alloc &) {
    return PLAINROOT_STATE_OUT_OF_MEMORY;
  } catch (...) {
    return PLAINROOT_STATE_INTERNAL_ERROR;
  }
}

struct UpdateCallbackScope {
  plainroot::state::detail::UpdateFrame frame;

  UpdateCallbackScope(const plainroot::state::detail::StoreData *store,
                      const plainroot::state::detail::TransactionData *draft) {
    frame.store = store;
    frame.draft = draft;
    frame.previous = plainroot::state::detail::active_update_frame;
    plainroot::state::detail::active_update_frame = &frame;
  }

  ~UpdateCallbackScope() {
    plainroot::state::detail::active_update_frame = frame.previous;
  }
};

} // namespace

extern "C" {

plainroot_state_result_v1
plainroot_state_store_update_v1(const plainroot_state_store *store,
                                plainroot_state_transform_fn_v1 transform,
                                plainroot_state_normalizer_fn_v1 normalizer,
                                plainroot_state_check_fn_v1 check,
                                void *context, uint64_t *revision) {
  if (store == nullptr || transform == nullptr || revision == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *revision = 0;
  if (plainroot::state::detail::update_callback_active(store->data.get()))
    return PLAINROOT_STATE_REENTRANT_OPERATION;

  return guarded([&]() -> plainroot_state_result_v1 {
    auto base_handle = std::make_unique<plainroot_state_snapshot>();
    {
      std::lock_guard lock(store->data->mutex);
      if (store->data->closed)
        return PLAINROOT_STATE_CLOSED;
      base_handle->store = store->data;
      base_handle->data = store->data->current;
    }
    plainroot_state_snapshot *base = base_handle.release();
    struct SnapshotRelease {
      plainroot_state_snapshot *handle;
      ~SnapshotRelease() { plainroot_state_snapshot_release_v1(handle); }
    } base_release{base};

    auto result = plainroot_state_snapshot_revision_v1(base, revision);
    if (result != PLAINROOT_STATE_OK)
      return result;

    plainroot_state_transaction *draft = nullptr;
    result = plainroot_state_transaction_begin_v1(base, &draft);
    if (result != PLAINROOT_STATE_OK)
      return result;
    struct TransactionRelease {
      plainroot_state_transaction *handle;
      ~TransactionRelease() { plainroot_state_transaction_release_v1(handle); }
    } draft_release{draft};

    plainroot_state_result_v1 callback_result = PLAINROOT_STATE_OK;
    bool ignored = false;
    {
      UpdateCallbackScope callback_scope(store->data.get(), draft->data.get());
      try {
        callback_result = transform(base, draft, context);
        ignored = callback_result == PLAINROOT_STATE_IGNORED;
        if (callback_result == PLAINROOT_STATE_OK && normalizer != nullptr) {
          callback_result = normalizer(draft, context);
          if (callback_result == PLAINROOT_STATE_IGNORED)
            callback_result = PLAINROOT_STATE_CALLBACK_FAILED;
        }
        if (callback_result == PLAINROOT_STATE_OK) {
          draft->data->sealed = true;
          if (check != nullptr) {
            callback_result = check(draft, context);
            if (callback_result == PLAINROOT_STATE_IGNORED)
              callback_result = PLAINROOT_STATE_CALLBACK_FAILED;
          }
        }
      } catch (...) {
        callback_result = PLAINROOT_STATE_CALLBACK_FAILED;
      }
    }

    if (ignored) {
      plainroot_state_transaction_abort_v1(draft);
      return PLAINROOT_STATE_IGNORED;
    }
    if (callback_result != PLAINROOT_STATE_OK) {
      plainroot_state_transaction_abort_v1(draft);
      return callback_result;
    }

    draft->data->sealed = true;
    return plainroot_state_transaction_commit_v1(draft, revision);
  });
}

} // extern "C"
