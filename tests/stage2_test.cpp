#include <plainroot/state/state.hpp>

#include <atomic>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace std::literals;
using plainroot::state::AnyKey;
using plainroot::state::ChangeBatchView;
using plainroot::state::Key;
using plainroot::state::Result;
using plainroot::state::Snapshot;
using plainroot::state::Store;
using plainroot::state::StoreOptions;
using plainroot::state::Subscription;
using plainroot::state::SubscriptionOptions;
using plainroot::state::Transaction;
using plainroot::state::UpdateCallbacks;

struct WakeupState {
  uint32_t calls = 0;
};

plainroot_state_result_v1 failed_wakeup(void *context) {
  ++static_cast<WakeupState *>(context)->calls;
  return PLAINROOT_STATE_CALLBACK_FAILED;
}

bool check(bool condition, std::string_view expression, int line) {
  if (condition)
    return true;
  std::cerr << "state-stage2-test:" << line << ": " << expression << '\n';
  return false;
}

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!check((condition), #condition, __LINE__))                             \
      return false;                                                            \
  } while (false)

bool create_store(Store &store, Key<int64_t> &count, Key<std::string> &name,
                  StoreOptions options = {}) {
  CHECK(Store::create(
            {
                {"count", PLAINROOT_STATE_VALUE_I64},
                {"name", PLAINROOT_STATE_VALUE_TEXT},
            },
            store, options) == PLAINROOT_STATE_OK);
  CHECK(store.key("count", count) == PLAINROOT_STATE_OK);
  CHECK(store.key("name", name) == PLAINROOT_STATE_OK);
  return true;
}

bool set_count(Store &store, const Key<int64_t> &count, int64_t value,
               uint64_t *revision_out = nullptr) {
  Snapshot snapshot;
  CHECK(store.snapshot(snapshot) == PLAINROOT_STATE_OK);
  Transaction transaction;
  CHECK(snapshot.begin(transaction) == PLAINROOT_STATE_OK);
  CHECK(transaction.set(count, value) == PLAINROOT_STATE_OK);
  uint64_t revision = 0;
  const Result result = transaction.commit(revision);
  if (revision_out != nullptr)
    *revision_out = revision;
  CHECK(result == PLAINROOT_STATE_OK || result == PLAINROOT_STATE_UNCHANGED);
  return true;
}

bool test_update_hooks() {
  Store store;
  Key<int64_t> count;
  Key<std::string> name;
  CHECK(create_store(store, count, name));

  bool nested_rejected = false;
  bool sealed_write_rejected = false;
  UpdateCallbacks callbacks;
  callbacks.transform = [&](const Snapshot &base, Transaction &draft) {
    uint64_t base_revision = 99;
    std::optional<int64_t> draft_count;
    if (base.revision(base_revision) != PLAINROOT_STATE_OK ||
        base_revision != 0 ||
        draft.set_text(name, "  Plainroot  "sv) != PLAINROOT_STATE_OK ||
        draft.set(count, int64_t{7}) != PLAINROOT_STATE_OK ||
        draft.get(count, draft_count) != PLAINROOT_STATE_OK || !draft_count ||
        *draft_count != 7)
      return PLAINROOT_STATE_INTERNAL_ERROR;

    UpdateCallbacks nested;
    nested.transform = [](const Snapshot &, Transaction &) {
      return PLAINROOT_STATE_OK;
    };
    uint64_t nested_revision = 0;
    nested_rejected = store.update(nested, nested_revision) ==
                      PLAINROOT_STATE_REENTRANT_OPERATION;
    return PLAINROOT_STATE_OK;
  };
  callbacks.normalize = [&](Transaction &draft) {
    std::optional<std::string> value;
    if (draft.get(name, value) != PLAINROOT_STATE_OK || !value)
      return PLAINROOT_STATE_INTERNAL_ERROR;
    const auto first = value->find_first_not_of(' ');
    const auto last = value->find_last_not_of(' ');
    const std::string trimmed = first == std::string::npos
                                    ? std::string{}
                                    : value->substr(first, last - first + 1);
    return draft.set_text(name, trimmed);
  };
  callbacks.check = [&](const Transaction &draft) {
    std::optional<std::string> value;
    std::optional<int64_t> number;
    if (draft.get(name, value) != PLAINROOT_STATE_OK || !value ||
        draft.get(count, number) != PLAINROOT_STATE_OK || !number)
      return PLAINROOT_STATE_INTERNAL_ERROR;
    auto &mutable_draft = const_cast<Transaction &>(draft);
    sealed_write_rejected =
        mutable_draft.set(count, int64_t{8}) == PLAINROOT_STATE_SEALED;
    return (*value == "Plainroot" && *number == 7) ? PLAINROOT_STATE_OK
                                                   : PLAINROOT_STATE_REJECTED;
  };

  uint64_t revision = 0;
  CHECK(store.update(callbacks, revision) == PLAINROOT_STATE_OK);
  CHECK(revision == 1 && nested_rejected && sealed_write_rejected);
  Snapshot committed;
  CHECK(store.snapshot(committed) == PLAINROOT_STATE_OK);
  std::optional<std::string> name_value;
  std::optional<int64_t> count_value;
  CHECK(committed.get(name, name_value) == PLAINROOT_STATE_OK);
  CHECK(name_value && *name_value == "Plainroot");
  CHECK(committed.get(count, count_value) == PLAINROOT_STATE_OK);
  CHECK(count_value && *count_value == 7);

  UpdateCallbacks rejected;
  rejected.transform = [&](const Snapshot &, Transaction &draft) {
    return draft.set(count, int64_t{70});
  };
  rejected.check = [&](const Transaction &draft) {
    std::optional<int64_t> value;
    if (draft.get(count, value) != PLAINROOT_STATE_OK || !value || *value != 70)
      return PLAINROOT_STATE_INTERNAL_ERROR;
    return PLAINROOT_STATE_REJECTED;
  };
  // Check callbacks use the same typed keys; this one rejects deliberately.
  CHECK(store.update(rejected, revision) == PLAINROOT_STATE_REJECTED);
  CHECK(revision == 1);

  bool later_hook_called = false;
  UpdateCallbacks ignored;
  ignored.transform = [](const Snapshot &, Transaction &) {
    return PLAINROOT_STATE_IGNORED;
  };
  ignored.normalize = [&](Transaction &) {
    later_hook_called = true;
    return PLAINROOT_STATE_OK;
  };
  CHECK(store.update(ignored, revision) == PLAINROOT_STATE_IGNORED);
  CHECK(revision == 1 && !later_hook_called);

  UpdateCallbacks throwing;
  throwing.transform = [](const Snapshot &, Transaction &) -> Result {
    throw std::runtime_error("callback failure");
  };
  CHECK(store.update(throwing, revision) == PLAINROOT_STATE_CALLBACK_FAILED);
  CHECK(revision == 1);

  Transaction escaped;
  bool borrowed_move_rejected = false;
  UpdateCallbacks borrowed_draft;
  borrowed_draft.transform = [&](const Snapshot &, Transaction &draft) {
    escaped = std::move(draft);
    borrowed_move_rejected = !escaped.valid() && draft.valid();
    return draft.set(count, int64_t{9});
  };
  CHECK(store.update(borrowed_draft, revision) == PLAINROOT_STATE_OK);
  CHECK(revision == 2 && borrowed_move_rejected && !escaped.valid());
  return true;
}

bool test_subscribe_snapshot_order_and_filtering() {
  Store store;
  Key<int64_t> count;
  Key<std::string> name;
  CHECK(create_store(store, count, name));

  std::vector<std::string> calls;
  Subscription first;
  SubscriptionOptions first_options;
  first_options.keys.emplace_back(count);
  first_options.selector = [&](const ChangeBatchView &batch, bool &selected) {
    uint64_t revision = 0;
    if (batch.revision(revision) != PLAINROOT_STATE_OK)
      return PLAINROOT_STATE_INTERNAL_ERROR;
    calls.push_back("selector-" + std::to_string(revision));
    selected = true;
    return PLAINROOT_STATE_OK;
  };
  first_options.filter = [&](const ChangeBatchView &, bool &accepted) {
    calls.push_back("filter");
    accepted = true;
    return PLAINROOT_STATE_OK;
  };
  first_options.reaction = [&](const ChangeBatchView &batch) {
    uint64_t revision = 0;
    size_t key_count = 0;
    AnyKey changed_key;
    Snapshot before;
    Snapshot after;
    std::optional<int64_t> old_value;
    std::optional<int64_t> new_value;
    if (batch.revision(revision) != PLAINROOT_STATE_OK ||
        batch.key_count(key_count) != PLAINROOT_STATE_OK || key_count != 1 ||
        batch.key(0, changed_key) != PLAINROOT_STATE_OK ||
        !changed_key.matches(count) ||
        batch.before_snapshot(before) != PLAINROOT_STATE_OK ||
        batch.after_snapshot(after) != PLAINROOT_STATE_OK)
      return PLAINROOT_STATE_INTERNAL_ERROR;
    const auto old_result = before.get(count, old_value);
    const auto new_result = after.get(count, new_value);
    if (new_result != PLAINROOT_STATE_OK || !new_value ||
        (revision == 1 && old_result != PLAINROOT_STATE_NOT_SET) ||
        (revision > 1 && (old_result != PLAINROOT_STATE_OK || !old_value)))
      return PLAINROOT_STATE_INTERNAL_ERROR;
    calls.push_back("first-" + std::to_string(revision));
    return PLAINROOT_STATE_OK;
  };

  Snapshot initial;
  CHECK(store.subscribe_and_snapshot(std::move(first_options), first,
                                     initial) == PLAINROOT_STATE_OK);
  uint64_t revision = 99;
  CHECK(initial.revision(revision) == PLAINROOT_STATE_OK && revision == 0);
  CHECK(set_count(store, count, 1));

  Subscription late;
  SubscriptionOptions late_options;
  late_options.keys.emplace_back(count);
  late_options.reaction = [&](const ChangeBatchView &batch) {
    uint64_t value = 0;
    if (batch.revision(value) != PLAINROOT_STATE_OK)
      return PLAINROOT_STATE_INTERNAL_ERROR;
    calls.push_back("late-" + std::to_string(value));
    return PLAINROOT_STATE_OK;
  };
  Snapshot at_one;
  CHECK(store.subscribe_and_snapshot(std::move(late_options), late, at_one) ==
        PLAINROOT_STATE_OK);
  CHECK(at_one.revision(revision) == PLAINROOT_STATE_OK && revision == 1);

  plainroot_state_dispatch_report_v1 report{};
  report.struct_size = sizeof(report);
  CHECK(store.dispatch(8, report) == PLAINROOT_STATE_OK);
  CHECK(report.batches_processed == 1 && report.work_remaining == 0);
  CHECK((calls == std::vector<std::string>{"selector-1", "filter", "first-1"}));

  CHECK(set_count(store, count, 2));
  report = {};
  report.struct_size = sizeof(report);
  CHECK(store.dispatch(8, report) == PLAINROOT_STATE_OK);
  CHECK(calls.size() == 7);
  CHECK(calls[3] == "selector-2" && calls[4] == "filter" &&
        calls[5] == "first-2" && calls[6] == "late-2");
  CHECK(first.unsubscribe(store) == PLAINROOT_STATE_OK);
  CHECK(late.unsubscribe(store) == PLAINROOT_STATE_OK);
  return true;
}

bool test_dispatch_budget_unsubscribe_and_reentrancy() {
  Store store;
  Key<int64_t> count;
  Key<std::string> name;
  CHECK(create_store(store, count, name));
  std::vector<std::string> calls;
  Subscription first;
  Subscription later;
  SubscriptionOptions first_options;
  first_options.keys.emplace_back(count);
  bool nested_update_done = false;
  bool later_unsubscribed = false;
  Result recursive_dispatch = PLAINROOT_STATE_OK;
  first_options.reaction = [&](const ChangeBatchView &) {
    calls.push_back("first");
    plainroot_state_dispatch_report_v1 nested_report{};
    nested_report.struct_size = sizeof(nested_report);
    recursive_dispatch = store.dispatch(1, nested_report);
    if (recursive_dispatch != PLAINROOT_STATE_REENTRANT_OPERATION)
      return PLAINROOT_STATE_INTERNAL_ERROR;
    if (!later_unsubscribed) {
      if (later.unsubscribe(store) != PLAINROOT_STATE_OK)
        return PLAINROOT_STATE_INTERNAL_ERROR;
      later_unsubscribed = true;
    }
    if (!nested_update_done) {
      nested_update_done = true;
      UpdateCallbacks callback;
      callback.transform = [&](const Snapshot &, Transaction &draft) {
        return draft.set(count, int64_t{2});
      };
      uint64_t revision = 0;
      if (store.update(callback, revision) != PLAINROOT_STATE_OK ||
          revision != 2)
        return PLAINROOT_STATE_INTERNAL_ERROR;
    }
    return PLAINROOT_STATE_OK;
  };
  CHECK(store.subscribe(std::move(first_options), first) == PLAINROOT_STATE_OK);

  SubscriptionOptions later_options;
  later_options.keys.emplace_back(count);
  later_options.reaction = [&](const ChangeBatchView &) {
    calls.push_back("later");
    return PLAINROOT_STATE_OK;
  };
  CHECK(store.subscribe(std::move(later_options), later) == PLAINROOT_STATE_OK);
  CHECK(set_count(store, count, 1));

  plainroot_state_dispatch_report_v1 report{};
  report.struct_size = sizeof(report);
  CHECK(store.dispatch(4, report) == PLAINROOT_STATE_OK);
  CHECK(report.batches_processed == 1 && report.work_remaining == 1);
  CHECK(calls == std::vector<std::string>{"first"});

  report = {};
  report.struct_size = sizeof(report);
  CHECK(store.dispatch(4, report) == PLAINROOT_STATE_OK);
  CHECK(report.batches_processed == 1 && report.work_remaining == 0);
  CHECK(calls == (std::vector<std::string>{"first", "first"}));
  CHECK(recursive_dispatch == PLAINROOT_STATE_REENTRANT_OPERATION);
  CHECK(first.unsubscribe(store) == PLAINROOT_STATE_OK);
  return true;
}

bool test_queue_limit_failures_and_owner_thread() {
  StoreOptions options;
  options.maximum_pending_batches = 1;
  options.maximum_subscriptions = 1;
  Store store;
  Key<int64_t> count;
  Key<std::string> name;
  CHECK(create_store(store, count, name, options));
  Subscription subscription;
  uint32_t reaction_calls = 0;
  SubscriptionOptions subscription_options;
  subscription_options.keys.emplace_back(count);
  subscription_options.reaction = [&](const ChangeBatchView &) {
    ++reaction_calls;
    return PLAINROOT_STATE_OK;
  };
  CHECK(store.subscribe(std::move(subscription_options), subscription) ==
        PLAINROOT_STATE_OK);

  Subscription extra;
  SubscriptionOptions extra_options;
  extra_options.reaction = [](const ChangeBatchView &) {
    return PLAINROOT_STATE_OK;
  };
  CHECK(store.subscribe(std::move(extra_options), extra) ==
        PLAINROOT_STATE_LIMIT_EXCEEDED);

  CHECK(set_count(store, count, 1));
  Snapshot base;
  CHECK(store.snapshot(base) == PLAINROOT_STATE_OK);
  Transaction second;
  CHECK(base.begin(second) == PLAINROOT_STATE_OK);
  CHECK(second.set(count, int64_t{2}) == PLAINROOT_STATE_OK);
  uint64_t revision = 99;
  CHECK(second.commit(revision) == PLAINROOT_STATE_LIMIT_EXCEEDED);
  CHECK(revision == 0);
  Snapshot current;
  CHECK(store.snapshot(current) == PLAINROOT_STATE_OK);
  CHECK(current.revision(revision) == PLAINROOT_STATE_OK && revision == 1);

  uint32_t discarded = 0;
  CHECK(store.discard_notifications(discarded) == PLAINROOT_STATE_OK);
  CHECK(discarded == 1);
  CHECK(set_count(store, count, 2));

  Result off_thread_dispatch = PLAINROOT_STATE_OK;
  std::thread other([&] {
    plainroot_state_dispatch_report_v1 report{};
    report.struct_size = sizeof(report);
    off_thread_dispatch = store.dispatch(1, report);
  });
  other.join();
  CHECK(off_thread_dispatch == PLAINROOT_STATE_WRONG_THREAD);

  plainroot_state_dispatch_report_v1 report{};
  report.struct_size = sizeof(report);
  CHECK(store.dispatch(1, report) == PLAINROOT_STATE_OK);
  CHECK(reaction_calls == 1);

  CHECK(set_count(store, count, 3));
  CHECK(store.close() == PLAINROOT_STATE_OK);
  CHECK(store.close() == PLAINROOT_STATE_OK);
  report = {};
  report.struct_size = sizeof(report);
  CHECK(store.dispatch(1, report) == PLAINROOT_STATE_OK);
  CHECK(report.batches_processed == 1 && reaction_calls == 2);

  Snapshot closed_snapshot;
  CHECK(store.snapshot(closed_snapshot) == PLAINROOT_STATE_OK);
  Transaction closed_transaction;
  CHECK(closed_snapshot.begin(closed_transaction) == PLAINROOT_STATE_OK);
  CHECK(closed_transaction.set(count, int64_t{4}) == PLAINROOT_STATE_OK);
  CHECK(closed_transaction.commit(revision) == PLAINROOT_STATE_CLOSED);
  CHECK(subscription.unsubscribe(store) == PLAINROOT_STATE_OK);
  return true;
}

bool test_failed_callbacks_and_wakeup() {
  Store store;
  Key<int64_t> count;
  Key<std::string> name;
  CHECK(create_store(store, count, name));

  uint32_t callback_calls = 0;
  std::weak_ptr<int> context_lifetime;
  auto context = std::make_shared<int>(1);
  context_lifetime = context;
  Subscription subscription;
  SubscriptionOptions options;
  options.keys.emplace_back(count);
  options.selector = [context, &callback_calls](const ChangeBatchView &,
                                                bool &) {
    ++callback_calls;
    return PLAINROOT_STATE_CALLBACK_FAILED;
  };
  options.reaction = [](const ChangeBatchView &) { return PLAINROOT_STATE_OK; };
  CHECK(store.subscribe(std::move(options), subscription) ==
        PLAINROOT_STATE_OK);
  context.reset();
  CHECK(!context_lifetime.expired());
  CHECK(set_count(store, count, 1));

  plainroot_state_dispatch_report_v1 report{};
  report.struct_size = sizeof(report);
  CHECK(store.dispatch(8, report) == PLAINROOT_STATE_CALLBACK_FAILED);
  CHECK(report.callbacks_failed == 1 && report.batches_processed == 1);
  CHECK(callback_calls == 1 && context_lifetime.expired());

  CHECK(set_count(store, count, 2));
  report = {};
  report.struct_size = sizeof(report);
  CHECK(store.dispatch(8, report) == PLAINROOT_STATE_OK);
  CHECK(report.callbacks_failed == 0 && callback_calls == 1);

  Subscription wake_subscription;
  SubscriptionOptions wake_options;
  wake_options.keys.emplace_back(count);
  wake_options.reaction = [](const ChangeBatchView &) {
    return PLAINROOT_STATE_OK;
  };
  CHECK(store.subscribe(std::move(wake_options), wake_subscription) ==
        PLAINROOT_STATE_OK);

  WakeupState wakeup_state;
  CHECK(store.set_wakeup(failed_wakeup, &wakeup_state) == PLAINROOT_STATE_OK);
  Snapshot base;
  CHECK(store.snapshot(base) == PLAINROOT_STATE_OK);
  Transaction update;
  CHECK(base.begin(update) == PLAINROOT_STATE_OK);
  CHECK(update.set(count, int64_t{3}) == PLAINROOT_STATE_OK);
  uint64_t revision = 0;
  CHECK(update.commit(revision) == PLAINROOT_STATE_WAKEUP_FAILED);
  CHECK(revision == 3 && wakeup_state.calls == 1);
  Snapshot committed;
  CHECK(store.snapshot(committed) == PLAINROOT_STATE_OK);
  std::optional<int64_t> value;
  CHECK(committed.get(count, value) == PLAINROOT_STATE_OK);
  CHECK(value && *value == 3);
  CHECK(store.set_wakeup(nullptr) == PLAINROOT_STATE_OK);
  uint32_t discarded = 0;
  CHECK(store.discard_notifications(discarded) == PLAINROOT_STATE_OK);
  CHECK(discarded == 1);
  CHECK(subscription.unsubscribe(store) == PLAINROOT_STATE_UNCHANGED);
  CHECK(wake_subscription.unsubscribe(store) == PLAINROOT_STATE_OK);
  return true;
}

bool test_clear_wakeup_after_close() {
  Store store;
  Key<int64_t> count;
  Key<std::string> name;
  CHECK(create_store(store, count, name));

  WakeupState wakeup_state;
  CHECK(store.set_wakeup(failed_wakeup, &wakeup_state) == PLAINROOT_STATE_OK);
  CHECK(store.close() == PLAINROOT_STATE_OK);
  CHECK(store.set_wakeup(nullptr) == PLAINROOT_STATE_OK);
  return true;
}

bool test_self_unsubscribe_defers_context_destruction() {
  Store store;
  Key<int64_t> count;
  Key<std::string> name;
  CHECK(create_store(store, count, name));

  Subscription subscription;
  auto lifetime = std::make_shared<int>(42);
  std::weak_ptr<int> lifetime_check = lifetime;
  Result unsubscribe_result = PLAINROOT_STATE_INTERNAL_ERROR;
  bool alive_during_callback = false;
  SubscriptionOptions options;
  options.keys.emplace_back(count);
  options.reaction = [&, lifetime](const ChangeBatchView &) {
    unsubscribe_result = subscription.unsubscribe(store);
    alive_during_callback = !lifetime_check.expired();
    return PLAINROOT_STATE_OK;
  };
  CHECK(store.subscribe(std::move(options), subscription) ==
        PLAINROOT_STATE_OK);
  lifetime.reset();
  CHECK(set_count(store, count, 1));

  plainroot_state_dispatch_report_v1 report{};
  report.struct_size = sizeof(report);
  CHECK(store.dispatch(4, report) == PLAINROOT_STATE_OK);
  CHECK(unsubscribe_result == PLAINROOT_STATE_OK && alive_during_callback);
  CHECK(lifetime_check.expired());
  return true;
}

bool test_unsubscribe_between_callbacks() {
  Store store;
  Key<int64_t> count;
  Key<std::string> name;
  CHECK(create_store(store, count, name));
  int64_t value = 0;
  for (const bool cancel_in_selector : {true, false}) {
    Subscription subscription;
    SubscriptionOptions options;
    bool filtered = false;
    bool reacted = false;
    options.selector = [&](const ChangeBatchView&, bool& selected) {
      selected = true;
      if (cancel_in_selector) return subscription.unsubscribe(store);
      return PLAINROOT_STATE_OK;
    };
    options.filter = [&](const ChangeBatchView&, bool& accepted) {
      filtered = true;
      accepted = true;
      return subscription.unsubscribe(store);
    };
    options.reaction = [&](const ChangeBatchView&) {
      reacted = true;
      return PLAINROOT_STATE_OK;
    };
    CHECK(store.subscribe(std::move(options), subscription) ==
          PLAINROOT_STATE_OK);
    CHECK(set_count(store, count, ++value));
    plainroot_state_dispatch_report_v1 report{};
    report.struct_size = sizeof(report);
    CHECK(store.dispatch(1, report) == PLAINROOT_STATE_OK);
    CHECK(filtered == !cancel_in_selector && !reacted);
  }
  return true;
}

bool test_subscribe_and_snapshot_commit_race() {
  Store store;
  Key<int64_t> count;
  Key<std::string> name;
  CHECK(create_store(store, count, name));
  Snapshot base;
  CHECK(store.snapshot(base) == PLAINROOT_STATE_OK);
  Transaction pending;
  CHECK(base.begin(pending) == PLAINROOT_STATE_OK);
  CHECK(pending.set(count, int64_t{5}) == PLAINROOT_STATE_OK);

  std::atomic<bool> start{false};
  Result commit_result = PLAINROOT_STATE_INTERNAL_ERROR;
  std::thread producer([&] {
    while (!start.load(std::memory_order_acquire))
      std::this_thread::yield();
    uint64_t revision = 0;
    commit_result = pending.commit(revision);
  });
  unsigned deliveries = 0;
  Subscription subscription;
  SubscriptionOptions subscription_options;
  subscription_options.keys.emplace_back(count);
  subscription_options.reaction = [&](const ChangeBatchView &) {
    ++deliveries;
    return PLAINROOT_STATE_OK;
  };
  Snapshot initial;
  start.store(true, std::memory_order_release);
  const Result subscribe_result = store.subscribe_and_snapshot(
      std::move(subscription_options), subscription, initial);
  producer.join();
  CHECK(subscribe_result == PLAINROOT_STATE_OK);
  CHECK(commit_result == PLAINROOT_STATE_OK);
  uint64_t revision = 0;
  CHECK(initial.revision(revision) == PLAINROOT_STATE_OK);
  plainroot_state_dispatch_report_v1 report{};
  report.struct_size = sizeof(report);
  CHECK(store.dispatch(8, report) == PLAINROOT_STATE_OK);
  CHECK(deliveries == (revision == 0 ? 1u : 0u));
  CHECK(subscription.unsubscribe(store) == PLAINROOT_STATE_OK);
  return true;
}

} // namespace

int main() {
  if (!test_update_hooks())
    return 1;
  if (!test_subscribe_snapshot_order_and_filtering())
    return 1;
  if (!test_dispatch_budget_unsubscribe_and_reentrancy())
    return 1;
  if (!test_queue_limit_failures_and_owner_thread())
    return 1;
  if (!test_failed_callbacks_and_wakeup())
    return 1;
  if (!test_clear_wakeup_after_close())
    return 1;
  if (!test_self_unsubscribe_defers_context_destruction())
    return 1;
  if (!test_unsubscribe_between_callbacks())
    return 1;
  if (!test_subscribe_and_snapshot_commit_race())
    return 1;
  std::cout << "state stage 2 tests passed\n";
  return 0;
}
