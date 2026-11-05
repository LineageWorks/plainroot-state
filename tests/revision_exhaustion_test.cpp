#include "internal.hpp"

#include <cstdio>
#include <limits>
#include <memory>
#include <mutex>

namespace {

bool check(bool condition, const char *message) {
  if (condition) return true;
  std::fprintf(stderr, "revision-exhaustion-test: %s\n", message);
  return false;
}

#define CHECK(condition) \
  do { \
    if (!check((condition), #condition)) return 1; \
  } while (false)

}  // namespace

int main() {
  constexpr char enabled_name[] = "enabled";
  plainroot_state_key_definition_v1 definition{};
  definition.struct_size = sizeof(definition);
  definition.name = enabled_name;
  definition.name_size = sizeof(enabled_name) - 1;
  definition.type = PLAINROOT_STATE_VALUE_BOOL;

  plainroot_state_store *store = nullptr;
  CHECK(plainroot_state_store_create_v1(&definition, 1, nullptr, &store) ==
        PLAINROOT_STATE_OK);

  plainroot_state_key_v1 enabled{};
  CHECK(plainroot_state_store_get_key_v1(
            store, enabled_name, sizeof(enabled_name) - 1, &enabled) ==
        PLAINROOT_STATE_OK);

  {
    std::lock_guard lock(store->data->mutex);
    auto exhausted =
        std::make_shared<plainroot::state::detail::SnapshotData>(
            *store->data->current);
    exhausted->revision = std::numeric_limits<uint64_t>::max();
    store->data->current = std::move(exhausted);
  }

  plainroot_state_snapshot *snapshot = nullptr;
  CHECK(plainroot_state_store_acquire_snapshot_v1(store, &snapshot) ==
        PLAINROOT_STATE_OK);
  uint64_t revision = 0;
  CHECK(plainroot_state_snapshot_revision_v1(snapshot, &revision) ==
            PLAINROOT_STATE_OK &&
        revision == std::numeric_limits<uint64_t>::max());

  plainroot_state_transaction *transaction = nullptr;
  CHECK(plainroot_state_transaction_begin_v1(snapshot, &transaction) ==
        PLAINROOT_STATE_OK);
  plainroot_state_value_v1 value{};
  value.struct_size = sizeof(value);
  value.type = PLAINROOT_STATE_VALUE_BOOL;
  value.as.boolean = 1;
  CHECK(plainroot_state_transaction_set_v1(transaction, enabled, &value) ==
        PLAINROOT_STATE_OK);

  revision = 99;
  CHECK(plainroot_state_transaction_commit_v1(transaction, &revision) ==
            PLAINROOT_STATE_REVISION_EXHAUSTED &&
        revision == 0);
  CHECK(plainroot_state_transaction_commit_v1(transaction, &revision) ==
        PLAINROOT_STATE_ALREADY_CONSUMED);

  plainroot_state_transaction_release_v1(transaction);
  plainroot_state_snapshot_release_v1(snapshot);

  CHECK(plainroot_state_store_acquire_snapshot_v1(store, &snapshot) ==
        PLAINROOT_STATE_OK);
  CHECK(plainroot_state_snapshot_revision_v1(snapshot, &revision) ==
            PLAINROOT_STATE_OK &&
        revision == std::numeric_limits<uint64_t>::max());
  plainroot_state_value_v1 published{};
  published.struct_size = sizeof(published);
  CHECK(plainroot_state_snapshot_get_v1(snapshot, enabled, &published) ==
        PLAINROOT_STATE_NOT_SET);

  plainroot_state_snapshot_release_v1(snapshot);
  plainroot_state_store_release_v1(store);
  return 0;
}
