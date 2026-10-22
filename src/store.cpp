#include "internal.hpp"

#include <limits>
#include <new>
#include <cstddef>
#include <string_view>
#include <thread>

namespace {

using plainroot::state::detail::KeyInfo;
using plainroot::state::detail::Limits;
using plainroot::state::detail::Schema;
using plainroot::state::detail::SnapshotData;
using plainroot::state::detail::StoreData;
using plainroot::state::detail::valid_utf8;

std::mutex schema_id_mutex;
uint64_t next_schema_id = 1;
bool schema_ids_exhausted = false;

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

plainroot_state_result_v1 allocate_schema_id(uint64_t& output) {
  std::lock_guard lock(schema_id_mutex);
  if (schema_ids_exhausted) return PLAINROOT_STATE_IDENTITY_EXHAUSTED;
  output = next_schema_id;
  if (next_schema_id == std::numeric_limits<uint64_t>::max()) {
    schema_ids_exhausted = true;
  } else {
    ++next_schema_id;
  }
  return PLAINROOT_STATE_OK;
}

template <typename Handle>
plainroot_state_result_v1 retain_handle(Handle* handle) noexcept {
  if (handle == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
  uint64_t references = handle->references.load(std::memory_order_relaxed);
  while (true) {
    if (references == std::numeric_limits<uint64_t>::max())
      return PLAINROOT_STATE_LIMIT_EXCEEDED;
    if (handle->references.compare_exchange_weak(
            references, references + 1, std::memory_order_relaxed,
            std::memory_order_relaxed))
      return PLAINROOT_STATE_OK;
  }
}

bool valid_definition_size(const plainroot_state_key_definition_v1& value) {
  return value.struct_size >= sizeof(plainroot_state_key_definition_v1);
}

}  // namespace

extern "C" {

uint32_t plainroot_state_abi_version_v1(void) { return 1; }

const char* plainroot_state_result_name_v1(plainroot_state_result_v1 result) {
  switch (result) {
    case PLAINROOT_STATE_OK: return "ok";
    case PLAINROOT_STATE_UNCHANGED: return "unchanged";
    case PLAINROOT_STATE_INVALID_ARGUMENT: return "invalid_argument";
    case PLAINROOT_STATE_OUT_OF_MEMORY: return "out_of_memory";
    case PLAINROOT_STATE_INTERNAL_ERROR: return "internal_error";
    case PLAINROOT_STATE_INVALID_UTF8: return "invalid_utf8";
    case PLAINROOT_STATE_DUPLICATE_KEY: return "duplicate_key";
    case PLAINROOT_STATE_UNKNOWN_KEY: return "unknown_key";
    case PLAINROOT_STATE_INVALID_KEY: return "invalid_key";
    case PLAINROOT_STATE_WRONG_SCHEMA: return "wrong_schema";
    case PLAINROOT_STATE_TYPE_MISMATCH: return "type_mismatch";
    case PLAINROOT_STATE_NOT_SET: return "not_set";
    case PLAINROOT_STATE_CONFLICT: return "conflict";
    case PLAINROOT_STATE_CLOSED: return "closed";
    case PLAINROOT_STATE_LIMIT_EXCEEDED: return "limit_exceeded";
    case PLAINROOT_STATE_REVISION_EXHAUSTED: return "revision_exhausted";
    case PLAINROOT_STATE_IDENTITY_EXHAUSTED: return "identity_exhausted";
    case PLAINROOT_STATE_ALREADY_CONSUMED: return "already_consumed";
    case PLAINROOT_STATE_NON_FINITE_NUMBER: return "non_finite_number";
    case PLAINROOT_STATE_REJECTED: return "rejected";
    case PLAINROOT_STATE_IGNORED: return "ignored";
    case PLAINROOT_STATE_WRONG_THREAD: return "wrong_thread";
    case PLAINROOT_STATE_REENTRANT_OPERATION: return "reentrant_operation";
    case PLAINROOT_STATE_CALLBACK_FAILED: return "callback_failed";
    case PLAINROOT_STATE_WAKEUP_FAILED: return "wakeup_failed";
    case PLAINROOT_STATE_SEALED: return "sealed";
    case PLAINROOT_STATE_STALE: return "stale";
  }
  return "unknown_result";
}

plainroot_state_result_v1 plainroot_state_store_create_v1(
    const plainroot_state_key_definition_v1* definitions,
    size_t definition_count,
    const plainroot_state_store_options_v1* options,
    plainroot_state_store** output) {
  if (output == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
  *output = nullptr;
  return guarded([&]() -> plainroot_state_result_v1 {
    if (definition_count != 0 && definitions == nullptr)
      return PLAINROOT_STATE_INVALID_ARGUMENT;

    Limits limits;
    if (options != nullptr) {
      constexpr size_t legacy_size =
          offsetof(plainroot_state_store_options_v1, maximum_snapshot_bytes) +
          sizeof(plainroot_state_store_options_v1::maximum_snapshot_bytes);
      if (options->struct_size < legacy_size)
        return PLAINROOT_STATE_INVALID_ARGUMENT;
      if (options->maximum_keys != 0)
        limits.maximum_keys = options->maximum_keys;
      if (options->maximum_text_bytes != 0)
        limits.maximum_text_bytes = options->maximum_text_bytes;
      if (options->maximum_snapshot_bytes != 0)
        limits.maximum_snapshot_bytes = options->maximum_snapshot_bytes;
      constexpr size_t subscriptions_size =
          offsetof(plainroot_state_store_options_v1, maximum_subscriptions) +
          sizeof(plainroot_state_store_options_v1::maximum_subscriptions);
      constexpr size_t batches_size =
          offsetof(plainroot_state_store_options_v1, maximum_pending_batches) +
          sizeof(plainroot_state_store_options_v1::maximum_pending_batches);
      if (options->struct_size >= subscriptions_size &&
          options->maximum_subscriptions != 0)
        limits.maximum_subscriptions = options->maximum_subscriptions;
      if (options->struct_size >= batches_size &&
          options->maximum_pending_batches != 0)
        limits.maximum_pending_batches = options->maximum_pending_batches;
    }
    if (definition_count > limits.maximum_keys ||
        definition_count > std::numeric_limits<uint32_t>::max())
      return PLAINROOT_STATE_LIMIT_EXCEEDED;

    auto schema = std::make_shared<Schema>();
    schema->keys.reserve(definition_count);
    schema->indexes.reserve(definition_count);
    for (size_t index = 0; index < definition_count; ++index) {
      const auto& definition = definitions[index];
      if (!valid_definition_size(definition) || definition.name == nullptr ||
          definition.name_size == 0)
        return PLAINROOT_STATE_INVALID_ARGUMENT;
      if (definition.name_size > PLAINROOT_STATE_MAX_KEY_NAME_BYTES)
        return PLAINROOT_STATE_LIMIT_EXCEEDED;
      if (!plainroot::state::detail::valid_value_type(definition.type))
        return PLAINROOT_STATE_TYPE_MISMATCH;
      const std::string_view name(definition.name, definition.name_size);
      if (name.find('\0') != std::string_view::npos)
        return PLAINROOT_STATE_INVALID_ARGUMENT;
      if (!valid_utf8(name)) return PLAINROOT_STATE_INVALID_UTF8;
      const uint32_t key_index = static_cast<uint32_t>(index);
      if (!schema->indexes.emplace(std::string(name), key_index).second)
        return PLAINROOT_STATE_DUPLICATE_KEY;
      schema->keys.push_back({std::string(name), definition.type});
    }

    const auto id_result = allocate_schema_id(schema->id);
    if (id_result != PLAINROOT_STATE_OK) return id_result;

    auto initial = std::make_shared<SnapshotData>();
    initial->schema = schema;
    initial->values.resize(definition_count);
    if (!plainroot::state::detail::snapshot_fits(
            *initial, limits.maximum_snapshot_bytes))
      return PLAINROOT_STATE_LIMIT_EXCEEDED;

    auto store_data = std::make_shared<StoreData>();
    store_data->schema = schema;
    store_data->current = std::move(initial);
    store_data->limits = limits;
    store_data->dispatcher_owner = std::this_thread::get_id();

    auto handle = std::make_unique<plainroot_state_store>();
    handle->data = std::move(store_data);
    *output = handle.release();
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1
plainroot_state_store_retain_v1(plainroot_state_store* store) {
  return retain_handle(store);
}

void plainroot_state_store_release_v1(plainroot_state_store* store) {
  if (store != nullptr &&
      store->references.fetch_sub(1, std::memory_order_acq_rel) == 1)
    delete store;
}

plainroot_state_result_v1
plainroot_state_store_close_v1(plainroot_state_store* store) {
  if (store == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (plainroot::state::detail::update_callback_active(store->data.get()))
    return PLAINROOT_STATE_REENTRANT_OPERATION;
  return guarded([&]() -> plainroot_state_result_v1 {
    std::lock_guard lock(store->data->mutex);
    store->data->closed = true;
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_store_get_key_v1(
    const plainroot_state_store* store, const char* name, size_t name_size,
    plainroot_state_key_v1* output) {
  if (output == nullptr || store == nullptr || name == nullptr || name_size == 0)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *output = {};
  if (name_size > PLAINROOT_STATE_MAX_KEY_NAME_BYTES)
    return PLAINROOT_STATE_LIMIT_EXCEEDED;
  const std::string_view key_name(name, name_size);
  if (key_name.find('\0') != std::string_view::npos)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (!valid_utf8(key_name)) return PLAINROOT_STATE_INVALID_UTF8;
  return guarded([&]() -> plainroot_state_result_v1 {
    const auto found = store->data->schema->indexes.find(std::string(key_name));
    if (found == store->data->schema->indexes.end())
      return PLAINROOT_STATE_UNKNOWN_KEY;
    const auto& info = store->data->schema->keys[found->second];
    *output = {store->data->schema->id, found->second, info.type};
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_store_acquire_snapshot_v1(
    const plainroot_state_store* store, plainroot_state_snapshot** output) {
  if (output == nullptr || store == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *output = nullptr;
  return guarded([&]() -> plainroot_state_result_v1 {
    std::shared_ptr<const SnapshotData> current;
    {
      std::lock_guard lock(store->data->mutex);
      current = store->data->current;
    }
    auto handle = std::make_unique<plainroot_state_snapshot>();
    handle->store = store->data;
    handle->data = std::move(current);
    *output = handle.release();
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1
plainroot_state_snapshot_retain_v1(plainroot_state_snapshot* snapshot) {
  return retain_handle(snapshot);
}

void plainroot_state_snapshot_release_v1(
    plainroot_state_snapshot* snapshot) {
  if (snapshot != nullptr &&
      snapshot->references.fetch_sub(1, std::memory_order_acq_rel) == 1)
    delete snapshot;
}

plainroot_state_result_v1 plainroot_state_snapshot_revision_v1(
    const plainroot_state_snapshot* snapshot, uint64_t* revision) {
  if (snapshot == nullptr || revision == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *revision = snapshot->data->revision;
  return PLAINROOT_STATE_OK;
}

plainroot_state_result_v1 plainroot_state_snapshot_get_v1(
    const plainroot_state_snapshot* snapshot, plainroot_state_key_v1 key,
    plainroot_state_value_v1* output) {
  if (snapshot == nullptr || output == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (output->struct_size < sizeof(plainroot_state_value_v1))
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  const uint32_t struct_size = output->struct_size;
  *output = {};
  output->struct_size = struct_size;
  const auto key_result =
      plainroot::state::detail::validate_key(*snapshot->data->schema, key);
  if (key_result != PLAINROOT_STATE_OK) return key_result;
  const auto& value = snapshot->data->values[key.index];
  if (std::holds_alternative<std::monostate>(value))
    return PLAINROOT_STATE_NOT_SET;
  plainroot::state::detail::write_value(value, *output);
  return PLAINROOT_STATE_OK;
}

}  // extern "C"
