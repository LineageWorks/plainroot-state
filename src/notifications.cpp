#include "internal.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <utility>

namespace plainroot::state::detail {

PendingBatch::PendingBatch(PendingBatch &&other) noexcept
    : batch(std::exchange(other.batch, nullptr)),
      targets(std::move(other.targets)) {}

PendingBatch &PendingBatch::operator=(PendingBatch &&other) noexcept {
  if (this == &other)
    return *this;
  if (batch != nullptr)
    plainroot_state_change_batch_release_v1(batch);
  batch = std::exchange(other.batch, nullptr);
  targets = std::move(other.targets);
  return *this;
}

PendingBatch::~PendingBatch() {
  if (batch != nullptr)
    plainroot_state_change_batch_release_v1(batch);
}

bool on_dispatcher_thread(const StoreData &store) noexcept {
  return store.dispatcher_owner == std::this_thread::get_id();
}

bool destroy_subscription_context(SubscriptionData &subscription) noexcept {
  if (subscription.context_destroyed)
    return false;
  subscription.context_destroyed = true;
  const auto destroy = subscription.destroy_context;
  void *context = subscription.context;
  subscription.destroy_context = nullptr;
  subscription.context = nullptr;
  if (destroy == nullptr)
    return false;
  try {
    destroy(context);
    return false;
  } catch (...) {
    return true;
  }
}

thread_local const WakeupHook *active_wakeup = nullptr;

plainroot_state_result_v1
invoke_wakeup(const std::shared_ptr<WakeupHook> &hook) noexcept {
  if (hook == nullptr)
    return PLAINROOT_STATE_OK;
  if (active_wakeup == hook.get()) {
    {
      std::lock_guard lock(hook->mutex);
      --hook->active_calls;
    }
    hook->idle.notify_all();
    return PLAINROOT_STATE_REENTRANT_OPERATION;
  }

  plainroot_state_result_v1 result = PLAINROOT_STATE_CALLBACK_FAILED;
  const auto *previous = active_wakeup;
  active_wakeup = hook.get();
  try {
    result = hook->callback(hook->context);
  } catch (...) {
    result = PLAINROOT_STATE_CALLBACK_FAILED;
  }
  active_wakeup = previous;
  {
    std::lock_guard lock(hook->mutex);
    --hook->active_calls;
  }
  hook->idle.notify_all();
  return result;
}

} // namespace plainroot::state::detail

namespace {

using plainroot::state::detail::BatchData;
using plainroot::state::detail::PendingBatch;
using plainroot::state::detail::StoreData;
using plainroot::state::detail::SubscriptionData;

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

template <typename Handle>
plainroot_state_result_v1 retain_handle(Handle *handle) noexcept {
  if (handle == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  uint64_t references = handle->references.load(std::memory_order_relaxed);
  while (true) {
    if (references == std::numeric_limits<uint64_t>::max())
      return PLAINROOT_STATE_LIMIT_EXCEEDED;
    if (handle->references.compare_exchange_weak(references, references + 1,
                                                 std::memory_order_relaxed,
                                                 std::memory_order_relaxed))
      return PLAINROOT_STATE_OK;
  }
}

void release_batch(plainroot_state_change_batch *batch) noexcept {
  if (batch != nullptr &&
      batch->references.fetch_sub(1, std::memory_order_acq_rel) == 1)
    delete batch;
}

plainroot_state_result_v1
make_subscription(const StoreData &store,
                  const plainroot_state_subscription_options_v1 *options,
                  std::shared_ptr<SubscriptionData> &output) {
  if (options == nullptr ||
      options->struct_size < sizeof(plainroot_state_subscription_options_v1) ||
      options->reaction == nullptr ||
      (options->key_count != 0 && options->keys == nullptr))
    return PLAINROOT_STATE_INVALID_ARGUMENT;

  auto subscription = std::make_shared<SubscriptionData>();
  subscription->selector = options->selector;
  subscription->filter = options->filter;
  subscription->reaction = options->reaction;
  subscription->context = options->context;
  subscription->destroy_context = options->destroy_context;

  if (options->key_count == 0) {
    subscription->key_indexes.reserve(store.schema->keys.size());
    for (size_t index = 0; index < store.schema->keys.size(); ++index)
      subscription->key_indexes.push_back(static_cast<uint32_t>(index));
  } else {
    subscription->key_indexes.reserve(options->key_count);
    for (size_t index = 0; index < options->key_count; ++index) {
      const auto result = plainroot::state::detail::validate_key(
          *store.schema, options->keys[index]);
      if (result != PLAINROOT_STATE_OK)
        return result;
      subscription->key_indexes.push_back(options->keys[index].index);
    }
    std::sort(subscription->key_indexes.begin(),
              subscription->key_indexes.end());
    if (std::adjacent_find(subscription->key_indexes.begin(),
                           subscription->key_indexes.end()) !=
        subscription->key_indexes.end())
      return PLAINROOT_STATE_INVALID_ARGUMENT;
  }

  output = std::move(subscription);
  return PLAINROOT_STATE_OK;
}

plainroot_state_result_v1
register_subscription(plainroot_state_store *store,
                      const plainroot_state_subscription_options_v1 *options,
                      plainroot_state_subscription **subscription_output,
                      plainroot_state_snapshot **snapshot_output) {
  if (subscription_output == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *subscription_output = nullptr;
  if (snapshot_output != nullptr)
    *snapshot_output = nullptr;
  if (store == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (!plainroot::state::detail::on_dispatcher_thread(*store->data))
    return PLAINROOT_STATE_WRONG_THREAD;

  return guarded([&]() -> plainroot_state_result_v1 {
    std::shared_ptr<SubscriptionData> data;
    const auto creation_result = make_subscription(*store->data, options, data);
    if (creation_result != PLAINROOT_STATE_OK)
      return creation_result;

    auto handle = std::make_unique<plainroot_state_subscription>();
    handle->store = store->data;
    handle->data = data;

    std::unique_ptr<plainroot_state_snapshot> snapshot;
    if (snapshot_output != nullptr)
      snapshot = std::make_unique<plainroot_state_snapshot>();

    {
      std::lock_guard lock(store->data->mutex);
      if (store->data->closed)
        return PLAINROOT_STATE_CLOSED;
      if (store->data->subscriptions.size() >=
          store->data->limits.maximum_subscriptions)
        return PLAINROOT_STATE_LIMIT_EXCEEDED;
      if (snapshot != nullptr) {
        snapshot->store = store->data;
        snapshot->data = store->data->current;
      }
      store->data->subscriptions.push_back(data);
    }

    *subscription_output = handle.release();
    if (snapshot_output != nullptr)
      *snapshot_output = snapshot.release();
    return PLAINROOT_STATE_OK;
  });
}

void deactivate_subscription(StoreData &store,
                             const std::shared_ptr<SubscriptionData> &data) {
  data->active.store(false, std::memory_order_release);
  const auto found =
      std::find(store.subscriptions.begin(), store.subscriptions.end(), data);
  if (found != store.subscriptions.end())
    store.subscriptions.erase(found);
}

bool run_callback(plainroot_state_result_v1 (*callback)(
                      const plainroot_state_change_batch *, uint8_t *, void *),
                  const plainroot_state_change_batch *batch,
                  SubscriptionData &subscription, bool &accepted) noexcept {
  if (callback == nullptr)
    return true;
  uint8_t output = 1;
  try {
    const auto result = callback(batch, &output, subscription.context);
    if (result != PLAINROOT_STATE_OK)
      return false;
    if (output > 1)
      return false;
    accepted = output != 0;
    return true;
  } catch (...) {
    return false;
  }
}

bool run_reaction(const plainroot_state_change_batch *batch,
                  SubscriptionData &subscription) noexcept {
  try {
    return subscription.reaction(batch, subscription.context) ==
           PLAINROOT_STATE_OK;
  } catch (...) {
    return false;
  }
}

} // namespace

extern "C" {

plainroot_state_result_v1
plainroot_state_store_set_wakeup_v1(plainroot_state_store *store,
                                    plainroot_state_wakeup_fn_v1 wakeup,
                                    void *context) {
  if (store == nullptr || (wakeup == nullptr && context != nullptr))
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (!plainroot::state::detail::on_dispatcher_thread(*store->data))
    return PLAINROOT_STATE_WRONG_THREAD;

  return guarded([&]() -> plainroot_state_result_v1 {
    std::shared_ptr<plainroot::state::detail::WakeupHook> replacement;
    if (wakeup != nullptr) {
      replacement = std::make_shared<plainroot::state::detail::WakeupHook>();
      replacement->callback = wakeup;
      replacement->context = context;
    }

    std::shared_ptr<plainroot::state::detail::WakeupHook> previous;
    {
      std::lock_guard lock(store->data->mutex);
      if (store->data->closed && wakeup != nullptr)
        return PLAINROOT_STATE_CLOSED;
      previous = store->data->wakeup;
      if (previous != nullptr &&
          plainroot::state::detail::active_wakeup == previous.get())
        return PLAINROOT_STATE_REENTRANT_OPERATION;
      store->data->wakeup = std::move(replacement);
    }
    if (previous == nullptr)
      return PLAINROOT_STATE_OK;
    std::unique_lock lock(previous->mutex);
    previous->idle.wait(lock, [&] { return previous->active_calls == 0; });
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_store_subscribe_v1(
    plainroot_state_store *store,
    const plainroot_state_subscription_options_v1 *options,
    plainroot_state_subscription **subscription) {
  return register_subscription(store, options, subscription, nullptr);
}

plainroot_state_result_v1 plainroot_state_store_subscribe_and_snapshot_v1(
    plainroot_state_store *store,
    const plainroot_state_subscription_options_v1 *options,
    plainroot_state_subscription **subscription,
    plainroot_state_snapshot **snapshot) {
  if (subscription != nullptr)
    *subscription = nullptr;
  if (snapshot != nullptr)
    *snapshot = nullptr;
  if (snapshot == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  return register_subscription(store, options, subscription, snapshot);
}

plainroot_state_result_v1
plainroot_state_store_dispatch_v1(plainroot_state_store *store,
                                  uint32_t maximum_batches,
                                  plainroot_state_dispatch_report_v1 *report) {
  if (store == nullptr || report == nullptr || maximum_batches == 0 ||
      report->struct_size < sizeof(plainroot_state_dispatch_report_v1))
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (!plainroot::state::detail::on_dispatcher_thread(*store->data))
    return PLAINROOT_STATE_WRONG_THREAD;

  return guarded([&]() -> plainroot_state_result_v1 {
    const uint32_t report_size = report->struct_size;
    *report = {};
    report->struct_size = report_size;

    size_t batches_to_process = 0;
    {
      std::lock_guard lock(store->data->mutex);
      if (store->data->dispatching)
        return PLAINROOT_STATE_REENTRANT_OPERATION;
      store->data->dispatching = true;
      batches_to_process =
          std::min<size_t>(store->data->notifications.size(), maximum_batches);
    }

    struct DispatchReset {
      std::shared_ptr<StoreData> store;
      ~DispatchReset() {
        std::lock_guard lock(store->mutex);
        store->dispatching = false;
      }
    } reset{store->data};

    for (size_t batch_index = 0; batch_index < batches_to_process;
         ++batch_index) {
      PendingBatch pending;
      {
        std::lock_guard lock(store->data->mutex);
        if (store->data->notifications.empty())
          break;
        pending = std::move(store->data->notifications.front());
        store->data->notifications.pop_front();
      }
      ++report->batches_processed;

      for (const auto &subscription : pending.targets) {
        if (!subscription->active.load(std::memory_order_acquire) ||
            subscription->disabled.load(std::memory_order_acquire))
          continue;

        subscription->callback_running = true;
        bool accepted = true;
        bool callback_ok = run_callback(subscription->selector, pending.batch,
                                        *subscription, accepted);
        if (callback_ok && accepted &&
            subscription->active.load(std::memory_order_acquire))
          callback_ok = run_callback(subscription->filter, pending.batch,
                                     *subscription, accepted);
        if (callback_ok && accepted &&
            subscription->active.load(std::memory_order_acquire))
          callback_ok = run_reaction(pending.batch, *subscription);
        subscription->callback_running = false;

        if (!callback_ok) {
          ++report->callbacks_failed;
          subscription->disabled.store(true, std::memory_order_release);
          std::lock_guard lock(store->data->mutex);
          deactivate_subscription(*store->data, subscription);
        }
        if (!subscription->active.load(std::memory_order_acquire) ||
            subscription->disabled.load(std::memory_order_acquire)) {
          if (plainroot::state::detail::destroy_subscription_context(
                  *subscription))
            ++report->callbacks_failed;
        }
      }
    }

    {
      std::lock_guard lock(store->data->mutex);
      report->work_remaining = store->data->notifications.empty() ? 0 : 1;
    }
    return report->callbacks_failed == 0 ? PLAINROOT_STATE_OK
                                         : PLAINROOT_STATE_CALLBACK_FAILED;
  });
}

plainroot_state_result_v1
plainroot_state_store_discard_notifications_v1(plainroot_state_store *store,
                                               uint32_t *discarded_batches) {
  if (store == nullptr || discarded_batches == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (!plainroot::state::detail::on_dispatcher_thread(*store->data))
    return PLAINROOT_STATE_WRONG_THREAD;
  return guarded([&]() -> plainroot_state_result_v1 {
    std::lock_guard lock(store->data->mutex);
    if (store->data->dispatching)
      return PLAINROOT_STATE_REENTRANT_OPERATION;
    if (store->data->notifications.size() >
        std::numeric_limits<uint32_t>::max())
      return PLAINROOT_STATE_LIMIT_EXCEEDED;
    *discarded_batches =
        static_cast<uint32_t>(store->data->notifications.size());
    store->data->notifications.clear();
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_subscription_retain_v1(
    plainroot_state_subscription *subscription) {
  return retain_handle(subscription);
}

void plainroot_state_subscription_release_v1(
    plainroot_state_subscription *subscription) {
  if (subscription != nullptr &&
      subscription->references.fetch_sub(1, std::memory_order_acq_rel) == 1)
    delete subscription;
}

plainroot_state_result_v1 plainroot_state_subscription_unsubscribe_v1(
    plainroot_state_store *store, plainroot_state_subscription *subscription) {
  if (store == nullptr || subscription == nullptr ||
      subscription->store != store->data)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (!plainroot::state::detail::on_dispatcher_thread(*store->data))
    return PLAINROOT_STATE_WRONG_THREAD;

  return guarded([&]() -> plainroot_state_result_v1 {
    auto data = subscription->data;
    {
      std::lock_guard lock(store->data->mutex);
      if (!data->active.exchange(false, std::memory_order_acq_rel))
        return PLAINROOT_STATE_UNCHANGED;
      const auto found = std::find(store->data->subscriptions.begin(),
                                   store->data->subscriptions.end(), data);
      if (found != store->data->subscriptions.end())
        store->data->subscriptions.erase(found);
    }
    if (data->callback_running)
      return PLAINROOT_STATE_OK;
    return plainroot::state::detail::destroy_subscription_context(*data)
               ? PLAINROOT_STATE_CALLBACK_FAILED
               : PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1
plainroot_state_change_batch_retain_v1(plainroot_state_change_batch *batch) {
  return retain_handle(batch);
}

void plainroot_state_change_batch_release_v1(
    plainroot_state_change_batch *batch) {
  release_batch(batch);
}

plainroot_state_result_v1 plainroot_state_change_batch_revision_v1(
    const plainroot_state_change_batch *batch, uint64_t *revision) {
  if (batch == nullptr || batch->data == nullptr || revision == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *revision = batch->data->after->revision;
  return PLAINROOT_STATE_OK;
}

plainroot_state_result_v1 plainroot_state_change_batch_key_count_v1(
    const plainroot_state_change_batch *batch, size_t *key_count) {
  if (batch == nullptr || batch->data == nullptr || key_count == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *key_count = batch->data->changed_keys.size();
  return PLAINROOT_STATE_OK;
}

plainroot_state_result_v1
plainroot_state_change_batch_key_v1(const plainroot_state_change_batch *batch,
                                    size_t index, plainroot_state_key_v1 *key) {
  if (batch == nullptr || batch->data == nullptr || key == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *key = {};
  if (index >= batch->data->changed_keys.size())
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *key = batch->data->changed_keys[index];
  return PLAINROOT_STATE_OK;
}

namespace {

plainroot_state_result_v1 acquire_batch_snapshot(
    const plainroot_state_change_batch *batch,
    std::shared_ptr<const plainroot::state::detail::SnapshotData> data,
    plainroot_state_snapshot **snapshot) {
  if (batch == nullptr || batch->data == nullptr || snapshot == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *snapshot = nullptr;
  return guarded([&]() -> plainroot_state_result_v1 {
    auto handle = std::make_unique<plainroot_state_snapshot>();
    handle->store = batch->data->store.lock();
    handle->data = std::move(data);
    *snapshot = handle.release();
    return PLAINROOT_STATE_OK;
  });
}

} // namespace

plainroot_state_result_v1 plainroot_state_change_batch_before_snapshot_v1(
    const plainroot_state_change_batch *batch,
    plainroot_state_snapshot **snapshot) {
  if (batch == nullptr || batch->data == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  return acquire_batch_snapshot(batch, batch->data->before, snapshot);
}

plainroot_state_result_v1 plainroot_state_change_batch_after_snapshot_v1(
    const plainroot_state_change_batch *batch,
    plainroot_state_snapshot **snapshot) {
  if (batch == nullptr || batch->data == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  return acquire_batch_snapshot(batch, batch->data->after, snapshot);
}

} // extern "C"
