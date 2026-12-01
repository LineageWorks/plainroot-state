#include <plainroot/state/state.hpp>

#include <cmath>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace std::literals;

using plainroot::state::Key;
using plainroot::state::Snapshot;
using plainroot::state::Store;
using plainroot::state::StoreOptions;
using plainroot::state::Transaction;

bool check(bool condition, std::string_view message, int line) {
  if (condition) return true;
  std::cerr << "state-api-test:" << line << ": " << message << '\n';
  return false;
}

#define CHECK(condition) \
  do { \
    if (!check((condition), #condition, __LINE__)) return false; \
  } while (false)

bool create_store(Store& store, Key<bool>& enabled, Key<int64_t>& count,
                  Key<uint64_t>& total, Key<double>& ratio,
                  Key<std::string>& title, Key<std::string>& unused,
                  Key<std::string>& untouched,
                  StoreOptions options = {}) {
  CHECK(Store::create({
      {"enabled", PLAINROOT_STATE_VALUE_BOOL},
      {"count", PLAINROOT_STATE_VALUE_I64},
      {"total", PLAINROOT_STATE_VALUE_U64},
      {"ratio", PLAINROOT_STATE_VALUE_F64},
      {"title", PLAINROOT_STATE_VALUE_TEXT},
      {"unused", PLAINROOT_STATE_VALUE_TEXT},
      {"untouched", PLAINROOT_STATE_VALUE_TEXT},
  }, store, options) == PLAINROOT_STATE_OK);
  CHECK(store.key("enabled", enabled) == PLAINROOT_STATE_OK);
  CHECK(store.key("count", count) == PLAINROOT_STATE_OK);
  CHECK(store.key("total", total) == PLAINROOT_STATE_OK);
  CHECK(store.key("ratio", ratio) == PLAINROOT_STATE_OK);
  CHECK(store.key("title", title) == PLAINROOT_STATE_OK);
  CHECK(store.key("unused", unused) == PLAINROOT_STATE_OK);
  CHECK(store.key("untouched", untouched) == PLAINROOT_STATE_OK);
  return true;
}

bool test_snapshot_and_transaction_semantics() {
  Store store;
  Key<bool> enabled;
  Key<int64_t> count;
  Key<uint64_t> total;
  Key<double> ratio;
  Key<std::string> title;
  Key<std::string> unused;
  Key<std::string> untouched;
  StoreOptions text_limit;
  text_limit.maximum_text_bytes = 16;
  CHECK(create_store(store, enabled, count, total, ratio, title, unused,
                     untouched, text_limit));

  Key<int64_t> wrong_type;
  CHECK(store.key("enabled", wrong_type) == PLAINROOT_STATE_TYPE_MISMATCH);
  Key<int64_t> missing;
  CHECK(store.key("missing", missing) == PLAINROOT_STATE_UNKNOWN_KEY);

  Snapshot initial;
  CHECK(store.snapshot(initial) == PLAINROOT_STATE_OK);
  uint64_t revision = 99;
  CHECK(initial.revision(revision) == PLAINROOT_STATE_OK);
  CHECK(revision == 0);

  std::optional<bool> enabled_value = true;
  std::optional<int64_t> count_value = 1;
  std::optional<uint64_t> total_value = 1;
  std::optional<double> ratio_value = 1.0;
  std::optional<std::string> title_value = "stale output";
  std::optional<std::string> untouched_value = "stale output";
  CHECK(initial.get(enabled, enabled_value) == PLAINROOT_STATE_NOT_SET);
  CHECK(initial.get(count, count_value) == PLAINROOT_STATE_NOT_SET);
  CHECK(initial.get(total, total_value) == PLAINROOT_STATE_NOT_SET);
  CHECK(initial.get(ratio, ratio_value) == PLAINROOT_STATE_NOT_SET);
  CHECK(initial.get(title, title_value) == PLAINROOT_STATE_NOT_SET);
  CHECK(initial.get(untouched, untouched_value) == PLAINROOT_STATE_NOT_SET);
  CHECK(!enabled_value && !count_value && !total_value && !ratio_value &&
        !title_value && !untouched_value);

  Transaction update;
  CHECK(initial.begin(update) == PLAINROOT_STATE_OK);
  CHECK(update.set(enabled, false) == PLAINROOT_STATE_OK);
  CHECK(update.set(count, int64_t{-42}) == PLAINROOT_STATE_OK);
  CHECK(update.set(total, uint64_t{9000000000}) == PLAINROOT_STATE_OK);
  CHECK(update.set(ratio, 0.0) == PLAINROOT_STATE_OK);
  CHECK(update.set_text(title, "Plainroot"sv) == PLAINROOT_STATE_OK);
  CHECK(update.set_text(unused, ""sv) == PLAINROOT_STATE_OK);
  CHECK(update.commit(revision) == PLAINROOT_STATE_OK);
  CHECK(revision == 1);
  CHECK(update.commit(revision) == PLAINROOT_STATE_ALREADY_CONSUMED);

  Snapshot current;
  CHECK(store.snapshot(current) == PLAINROOT_STATE_OK);
  CHECK(current.revision(revision) == PLAINROOT_STATE_OK && revision == 1);
  CHECK(current.get(enabled, enabled_value) == PLAINROOT_STATE_OK);
  CHECK(enabled_value && !*enabled_value);
  CHECK(current.get(count, count_value) == PLAINROOT_STATE_OK);
  CHECK(count_value && *count_value == -42);
  CHECK(current.get(total, total_value) == PLAINROOT_STATE_OK);
  CHECK(total_value && *total_value == 9000000000);
  CHECK(current.get(ratio, ratio_value) == PLAINROOT_STATE_OK);
  CHECK(ratio_value && *ratio_value == 0.0 && !std::signbit(*ratio_value));
  CHECK(current.get(title, title_value) == PLAINROOT_STATE_OK);
  CHECK(title_value && *title_value == "Plainroot");
  CHECK(current.get(unused, title_value) == PLAINROOT_STATE_OK);
  CHECK(title_value && title_value->empty());

  // A retained snapshot is immutable after a later commit.
  CHECK(initial.get(enabled, enabled_value) == PLAINROOT_STATE_NOT_SET);
  CHECK(!enabled_value);

  Transaction no_change;
  CHECK(current.begin(no_change) == PLAINROOT_STATE_OK);
  CHECK(no_change.set(enabled, false) == PLAINROOT_STATE_OK);
  CHECK(no_change.set(count, int64_t{-42}) == PLAINROOT_STATE_OK);
  CHECK(no_change.set(ratio, -0.0) == PLAINROOT_STATE_OK);
  CHECK(no_change.unset(untouched) == PLAINROOT_STATE_OK);
  CHECK(no_change.commit(revision) == PLAINROOT_STATE_UNCHANGED);
  CHECK(revision == 1);

  Snapshot after_no_change;
  CHECK(store.snapshot(after_no_change) == PLAINROOT_STATE_OK);
  CHECK(after_no_change.get(ratio, ratio_value) == PLAINROOT_STATE_OK);
  CHECK(ratio_value && *ratio_value == 0.0 && !std::signbit(*ratio_value));

  // Failed edits do not discard other valid edits in the transaction.
  Transaction partial;
  CHECK(after_no_change.begin(partial) == PLAINROOT_STATE_OK);
  CHECK(partial.set(enabled, true) == PLAINROOT_STATE_OK);
  const std::string bad_utf8("\xc0\xaf", 2);
  CHECK(partial.set_text(title, bad_utf8) == PLAINROOT_STATE_INVALID_UTF8);
  CHECK(partial.set(ratio, std::numeric_limits<double>::infinity()) ==
        PLAINROOT_STATE_NON_FINITE_NUMBER);
  CHECK(partial.set_text(title, std::string(17, 'x')) ==
        PLAINROOT_STATE_LIMIT_EXCEEDED);
  CHECK(partial.commit(revision) == PLAINROOT_STATE_OK);
  CHECK(revision == 2);

  Snapshot changed;
  CHECK(store.snapshot(changed) == PLAINROOT_STATE_OK);
  CHECK(changed.get(enabled, enabled_value) == PLAINROOT_STATE_OK);
  CHECK(enabled_value && *enabled_value);
  CHECK(changed.get(title, title_value) == PLAINROOT_STATE_OK);
  CHECK(title_value && *title_value == "Plainroot");

  // Stale transactions conflict even when they contain no changes.
  Transaction stale_noop;
  CHECK(after_no_change.begin(stale_noop) == PLAINROOT_STATE_OK);
  Transaction winner;
  CHECK(changed.begin(winner) == PLAINROOT_STATE_OK);
  CHECK(winner.set(count, int64_t{7}) == PLAINROOT_STATE_OK);
  CHECK(winner.commit(revision) == PLAINROOT_STATE_OK);
  CHECK(revision == 3);
  CHECK(stale_noop.commit(revision) == PLAINROOT_STATE_CONFLICT);
  CHECK(stale_noop.commit(revision) == PLAINROOT_STATE_ALREADY_CONSUMED);

  // Closing blocks commits while already-published snapshots stay readable.
  Snapshot before_close;
  CHECK(store.snapshot(before_close) == PLAINROOT_STATE_OK);
  Transaction after_close;
  CHECK(before_close.begin(after_close) == PLAINROOT_STATE_OK);
  CHECK(after_close.set(enabled, false) == PLAINROOT_STATE_OK);

  CHECK(store.retain(store) == PLAINROOT_STATE_OK && store.valid());
  CHECK(before_close.retain(before_close) == PLAINROOT_STATE_OK &&
        before_close.valid());
  Store retained_store;
  CHECK(store.retain(retained_store) == PLAINROOT_STATE_OK);
  Snapshot retained_from_store;
  CHECK(retained_store.snapshot(retained_from_store) == PLAINROOT_STATE_OK);
  Snapshot retained_snapshot;
  CHECK(before_close.retain(retained_snapshot) == PLAINROOT_STATE_OK);

  CHECK(store.close() == PLAINROOT_STATE_OK);
  CHECK(store.close() == PLAINROOT_STATE_OK);
  CHECK(after_close.commit(revision) == PLAINROOT_STATE_CLOSED);
  CHECK(after_close.commit(revision) == PLAINROOT_STATE_ALREADY_CONSUMED);
  CHECK(before_close.get(enabled, enabled_value) == PLAINROOT_STATE_OK);
  CHECK(enabled_value && *enabled_value);

  before_close = Snapshot{};
  store = Store{};
  CHECK(retained_snapshot.get(enabled, enabled_value) == PLAINROOT_STATE_OK);
  CHECK(enabled_value && *enabled_value);
  retained_store = Store{};
  CHECK(retained_from_store.get(count, count_value) == PLAINROOT_STATE_OK);
  CHECK(count_value && *count_value == 7);
  return true;
}

bool test_schema_and_limits() {
  Store store;
  CHECK(Store::create({
      {"duplicate", PLAINROOT_STATE_VALUE_BOOL},
      {"duplicate", PLAINROOT_STATE_VALUE_I64},
  }, store) == PLAINROOT_STATE_DUPLICATE_KEY);
  CHECK(!store.valid());

  StoreOptions one_key;
  one_key.maximum_keys = 1;
  CHECK(Store::create({
      {"first", PLAINROOT_STATE_VALUE_BOOL},
      {"second", PLAINROOT_STATE_VALUE_BOOL},
  }, store, one_key) == PLAINROOT_STATE_LIMIT_EXCEEDED);

  const std::string invalid_utf8_name("\xff", 1);
  CHECK(Store::create({{invalid_utf8_name, PLAINROOT_STATE_VALUE_BOOL}}, store) ==
        PLAINROOT_STATE_INVALID_UTF8);

  StoreOptions constrained;
  constrained.maximum_text_bytes = 16;
  constrained.maximum_snapshot_bytes = 4096;
  Key<std::string> text;
  CHECK(Store::create({{"text", PLAINROOT_STATE_VALUE_TEXT}}, store,
                      constrained) == PLAINROOT_STATE_OK);
  CHECK(store.key("text", text) == PLAINROOT_STATE_OK);
  Snapshot initial;
  CHECK(store.snapshot(initial) == PLAINROOT_STATE_OK);
  Transaction update;
  CHECK(initial.begin(update) == PLAINROOT_STATE_OK);
  CHECK(update.set_text(text, std::string(17, 'a')) ==
        PLAINROOT_STATE_LIMIT_EXCEEDED);
  CHECK(update.set_text(text, std::string(129, 'a')) ==
        PLAINROOT_STATE_LIMIT_EXCEEDED);
  CHECK(update.abort() == PLAINROOT_STATE_OK);
  CHECK(update.abort() == PLAINROOT_STATE_ALREADY_CONSUMED);

  StoreOptions snapshot_limit;
  snapshot_limit.maximum_text_bytes = 16384;
  snapshot_limit.maximum_snapshot_bytes = 4096;
  Key<std::string> snapshot_text;
  CHECK(Store::create({{"snapshot-text", PLAINROOT_STATE_VALUE_TEXT}}, store,
                      snapshot_limit) == PLAINROOT_STATE_OK);
  CHECK(store.key("snapshot-text", snapshot_text) == PLAINROOT_STATE_OK);
  Snapshot snapshot_base;
  CHECK(store.snapshot(snapshot_base) == PLAINROOT_STATE_OK);
  Transaction snapshot_update;
  CHECK(snapshot_base.begin(snapshot_update) == PLAINROOT_STATE_OK);
  CHECK(snapshot_update.set_text(snapshot_text, std::string(8192, 'b')) ==
        PLAINROOT_STATE_LIMIT_EXCEEDED);
  CHECK(snapshot_update.abort() == PLAINROOT_STATE_OK);
  return true;
}

}  // namespace

int main() {
  if (!test_snapshot_and_transaction_semantics()) return 1;
  if (!test_schema_and_limits()) return 1;
  std::cout << "state API tests passed\n";
  return 0;
}
