#include <plainroot/state/state.h>
#include <plainroot/state/form.h>

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define CHECK(condition) \
  do { \
    if (!(condition)) { \
      fprintf(stderr, "c-api-test:%d: %s\n", __LINE__, #condition); \
      return 1; \
    } \
  } while (0)

typedef struct update_context {
  const plainroot_state_store *store;
  plainroot_state_key_v1 key;
  uint32_t transform_calls;
  plainroot_state_result_v1 nested_result;
} update_context;

static plainroot_state_result_v1 nested_transform(
    const plainroot_state_snapshot *base,
    plainroot_state_transaction *draft, void *context) {
  (void)base;
  (void)draft;
  (void)context;
  return PLAINROOT_STATE_OK;
}

static plainroot_state_result_v1 update_transform(
    const plainroot_state_snapshot *base,
    plainroot_state_transaction *draft, void *opaque) {
  (void)base;
  update_context *context = (update_context *)opaque;
  context->transform_calls++;
  plainroot_state_value_v1 value = {0};
  value.struct_size = sizeof(value);
  value.type = PLAINROOT_STATE_VALUE_BOOL;
  value.as.boolean = 0;
  plainroot_state_result_v1 result =
      plainroot_state_transaction_set_v1(draft, context->key, &value);
  if (result != PLAINROOT_STATE_OK) return result;
  uint64_t nested_revision = 0;
  context->nested_result = plainroot_state_store_update_v1(
      context->store, nested_transform, NULL, NULL, NULL, &nested_revision);
  return PLAINROOT_STATE_OK;
}

static plainroot_state_result_v1 update_check(
    const plainroot_state_transaction *draft, void *opaque) {
  update_context *context = (update_context *)opaque;
  plainroot_state_value_v1 value = {0};
  value.struct_size = sizeof(value);
  const plainroot_state_result_v1 result =
      plainroot_state_transaction_get_v1(draft, context->key, &value);
  if (result != PLAINROOT_STATE_OK) return result;
  if (value.type != PLAINROOT_STATE_VALUE_BOOL || value.as.boolean != 0)
    return PLAINROOT_STATE_REJECTED;
  return PLAINROOT_STATE_OK;
}

typedef struct observer_context {
  uint32_t calls;
  uint32_t destroyed;
  uint64_t revision;
} observer_context;

static plainroot_state_result_v1 observer_reaction(
    const plainroot_state_change_batch *batch, void *opaque) {
  observer_context *context = (observer_context *)opaque;
  size_t changed_keys = 0;
  const plainroot_state_result_v1 result =
      plainroot_state_change_batch_key_count_v1(batch, &changed_keys);
  if (result != PLAINROOT_STATE_OK || changed_keys != 1)
    return PLAINROOT_STATE_INTERNAL_ERROR;
  context->calls++;
  return plainroot_state_change_batch_revision_v1(batch, &context->revision);
}

static void observer_destroy(void *opaque) {
  observer_context *context = (observer_context *)opaque;
  context->destroyed++;
}

static int test_form_c_api(void) {
  plainroot_state_form_field_definition_v1 field_definition = {0};
  field_definition.struct_size = sizeof(field_definition);
  field_definition.name = "age";
  field_definition.name_size = sizeof("age") - 1;
  field_definition.initial_value = "4";
  field_definition.initial_value_size = sizeof("4") - 1;
  field_definition.has_initial_accepted_value = 1;
  field_definition.initial_accepted_value.struct_size =
      sizeof(plainroot_state_value_v1);
  field_definition.initial_accepted_value.type = PLAINROOT_STATE_VALUE_I64;
  field_definition.initial_accepted_value.as.i64 = 4;

  plainroot_state_form *form = NULL;
  CHECK(plainroot_state_form_create_v1(&field_definition, 1, NULL, &form) ==
        PLAINROOT_STATE_OK);
  plainroot_state_form_snapshot *snapshot = NULL;
  CHECK(plainroot_state_form_snapshot_acquire_v1(form, &snapshot) ==
        PLAINROOT_STATE_OK);

  plainroot_state_form_field_v1 field = {0};
  field.struct_size = sizeof(field);
  CHECK(plainroot_state_form_snapshot_field_v1(snapshot, 0, &field) ==
        PLAINROOT_STATE_OK);
  CHECK(field.has_accepted_value == 1 &&
        field.accepted_value.type == PLAINROOT_STATE_VALUE_I64 &&
        field.accepted_value.as.i64 == 4 && field.has_parsed_value == 0);

  uint64_t first_generation = 0;
  uint64_t generation = 0;
  CHECK(plainroot_state_form_set_draft_v1(form, "age", 3, "5", 1, 1,
                                           &generation) == PLAINROOT_STATE_OK);
  CHECK(plainroot_state_form_begin_validation_v1(form, "age", 3,
                                                  &first_generation) ==
        PLAINROOT_STATE_OK);
  CHECK(plainroot_state_form_begin_validation_v1(form, "age", 3,
                                                  &generation) ==
        PLAINROOT_STATE_OK);
  plainroot_state_value_v1 parsed = {0};
  parsed.struct_size = sizeof(parsed);
  parsed.type = PLAINROOT_STATE_VALUE_I64;
  parsed.as.i64 = 5;
  uint8_t applied = 1;
  CHECK(plainroot_state_form_complete_validation_v1(
            form, "age", 3, first_generation, 1, &parsed, NULL, 0,
            &applied) == PLAINROOT_STATE_STALE);
  CHECK(applied == 0);
  CHECK(plainroot_state_form_complete_validation_v1(
            form, "age", 3, generation, 1, &parsed, NULL, 0,
            &applied) == PLAINROOT_STATE_OK);
  CHECK(applied == 1);
  plainroot_state_form_snapshot_release_v1(snapshot);
  CHECK(plainroot_state_form_snapshot_acquire_v1(form, &snapshot) ==
        PLAINROOT_STATE_OK);
  field = (plainroot_state_form_field_v1){0};
  field.struct_size = sizeof(field);
  CHECK(plainroot_state_form_snapshot_field_v1(snapshot, 0, &field) ==
        PLAINROOT_STATE_OK);
  CHECK(field.has_parsed_value == 1 &&
        field.parsed_value.type == PLAINROOT_STATE_VALUE_I64 &&
        field.parsed_value.as.i64 == 5 &&
        field.accepted_value.as.i64 == 4 && field.dirty == 1);
  CHECK(plainroot_state_form_clear_validation_v1(form, "age", 3) ==
        PLAINROOT_STATE_OK);
  plainroot_state_form_snapshot_release_v1(snapshot);
  CHECK(plainroot_state_form_snapshot_acquire_v1(form, &snapshot) ==
        PLAINROOT_STATE_OK);
  field = (plainroot_state_form_field_v1){0};
  field.struct_size = sizeof(field);
  CHECK(plainroot_state_form_snapshot_field_v1(snapshot, 0, &field) ==
        PLAINROOT_STATE_OK);
  CHECK(field.draft_size == 1 && memcmp(field.draft, "5", 1) == 0 &&
        field.touched == 1 &&
        field.validation_state == PLAINROOT_STATE_FORM_UNVALIDATED &&
        field.diagnostic_count == 0 && field.has_parsed_value == 0);
  CHECK(plainroot_state_form_begin_validation_v1(form, "age", 3,
                                                  &generation) ==
        PLAINROOT_STATE_OK);
  CHECK(plainroot_state_form_clear_validation_v1(form, "age", 3) ==
        PLAINROOT_STATE_OK);
  CHECK(plainroot_state_form_complete_validation_v1(
            form, "age", 3, generation, 1, &parsed, NULL, 0,
            &applied) == PLAINROOT_STATE_STALE);
  CHECK(applied == 0);
  plainroot_state_form_snapshot_release_v1(snapshot);
  CHECK(plainroot_state_form_snapshot_acquire_v1(form, &snapshot) ==
        PLAINROOT_STATE_OK);
  CHECK(plainroot_state_form_begin_validation_v1(form, "age", 3,
                                                  &generation) ==
        PLAINROOT_STATE_OK);
  CHECK(plainroot_state_form_complete_validation_v1(
            form, "age", 3, generation, 1, &parsed, NULL, 0,
            &applied) == PLAINROOT_STATE_OK);
  CHECK(plainroot_state_form_accept_v1(form) == PLAINROOT_STATE_OK);
  plainroot_state_form_snapshot_release_v1(snapshot);
  CHECK(plainroot_state_form_snapshot_acquire_v1(form, &snapshot) ==
        PLAINROOT_STATE_OK);
  field = (plainroot_state_form_field_v1){0};
  field.struct_size = sizeof(field);
  CHECK(plainroot_state_form_snapshot_field_v1(snapshot, 0, &field) ==
        PLAINROOT_STATE_OK);
  CHECK(field.baseline_size == 1 && memcmp(field.baseline, "5", 1) == 0 &&
        field.accepted_value.type == PLAINROOT_STATE_VALUE_I64 &&
        field.accepted_value.as.i64 == 5 && field.dirty == 0);
  plainroot_state_form_snapshot_release_v1(snapshot);
  plainroot_state_form_release_v1(form);
  return 0;
}

int main(void) {
  plainroot_state_key_definition_v1 definitions[] = {
      {
          .struct_size = sizeof(plainroot_state_key_definition_v1),
          .name = "enabled",
          .name_size = sizeof("enabled") - 1,
          .type = PLAINROOT_STATE_VALUE_BOOL,
      },
      {
          .struct_size = sizeof(plainroot_state_key_definition_v1),
          .name = "label",
          .name_size = sizeof("label") - 1,
          .type = PLAINROOT_STATE_VALUE_TEXT,
      },
  };
  plainroot_state_store *store = NULL;
  CHECK(plainroot_state_abi_version_v1() == 1);
  CHECK(strcmp(plainroot_state_result_name_v1(PLAINROOT_STATE_CONFLICT),
               "conflict") == 0);
  CHECK(test_form_c_api() == 0);
  CHECK(plainroot_state_store_create_v1(definitions, 2, NULL, &store) ==
        PLAINROOT_STATE_OK);
  CHECK(store != NULL);

  plainroot_state_key_v1 key = {0};
  CHECK(plainroot_state_store_get_key_v1(store, "enabled", 7, &key) ==
        PLAINROOT_STATE_OK);
  CHECK(key.type == PLAINROOT_STATE_VALUE_BOOL);
  plainroot_state_key_v1 label_key = {0};
  CHECK(plainroot_state_store_get_key_v1(store, "label", 5, &label_key) ==
        PLAINROOT_STATE_OK);
  CHECK(label_key.type == PLAINROOT_STATE_VALUE_TEXT);
  CHECK(plainroot_state_store_get_key_v1(store, "missing", 7, &key) ==
        PLAINROOT_STATE_UNKNOWN_KEY);
  CHECK(key.schema_id == 0);
  CHECK(plainroot_state_store_get_key_v1(store, "enabled", 7, &key) ==
        PLAINROOT_STATE_OK);

  plainroot_state_snapshot *initial = NULL;
  CHECK(plainroot_state_store_acquire_snapshot_v1(store, &initial) ==
        PLAINROOT_STATE_OK);
  plainroot_state_value_v1 value = {0};
  value.struct_size = sizeof(value);
  CHECK(plainroot_state_snapshot_get_v1(initial, key, &value) ==
        PLAINROOT_STATE_NOT_SET);

  plainroot_state_store *other_store = NULL;
  CHECK(plainroot_state_store_create_v1(definitions, 2, NULL, &other_store) ==
        PLAINROOT_STATE_OK);
  plainroot_state_key_v1 foreign_key = {0};
  CHECK(plainroot_state_store_get_key_v1(other_store, "enabled", 7,
                                         &foreign_key) == PLAINROOT_STATE_OK);
  CHECK(plainroot_state_snapshot_get_v1(initial, foreign_key, &value) ==
        PLAINROOT_STATE_WRONG_SCHEMA);
  plainroot_state_store_release_v1(other_store);

  plainroot_state_value_v1 too_small = {0};
  too_small.struct_size = sizeof(uint32_t);
  CHECK(plainroot_state_snapshot_get_v1(initial, key, &too_small) ==
        PLAINROOT_STATE_INVALID_ARGUMENT);

  plainroot_state_transaction *transaction = NULL;
  CHECK(plainroot_state_transaction_begin_v1(initial, &transaction) ==
        PLAINROOT_STATE_OK);
  plainroot_state_value_v1 wrong_type = {0};
  wrong_type.struct_size = sizeof(wrong_type);
  wrong_type.type = PLAINROOT_STATE_VALUE_I64;
  wrong_type.as.i64 = 1;
  CHECK(plainroot_state_transaction_set_v1(transaction, key, &wrong_type) ==
        PLAINROOT_STATE_TYPE_MISMATCH);

  plainroot_state_value_v1 invalid_boolean = {0};
  invalid_boolean.struct_size = sizeof(invalid_boolean);
  invalid_boolean.type = PLAINROOT_STATE_VALUE_BOOL;
  invalid_boolean.as.boolean = 2;
  CHECK(plainroot_state_transaction_set_v1(transaction, key,
                                           &invalid_boolean) ==
        PLAINROOT_STATE_INVALID_ARGUMENT);

  value.type = PLAINROOT_STATE_VALUE_BOOL;
  value.as.boolean = 1;
  CHECK(plainroot_state_transaction_set_v1(transaction, key, &value) ==
        PLAINROOT_STATE_OK);
  char label_source[] = "hello";
  plainroot_state_value_v1 text_value = {0};
  text_value.struct_size = sizeof(text_value);
  text_value.type = PLAINROOT_STATE_VALUE_TEXT;
  text_value.as.text.data = label_source;
  text_value.as.text.size = sizeof(label_source) - 1;
  CHECK(plainroot_state_transaction_set_v1(transaction, label_key,
                                           &text_value) == PLAINROOT_STATE_OK);
  label_source[0] = 'X';
  plainroot_state_key_v1 invalid_key = key;
  invalid_key.index = 9;
  CHECK(plainroot_state_transaction_unset_v1(transaction, invalid_key) ==
        PLAINROOT_STATE_INVALID_KEY);

  uint64_t revision = 0;
  CHECK(plainroot_state_transaction_commit_v1(transaction, &revision) ==
        PLAINROOT_STATE_OK);
  CHECK(revision == 1);
  CHECK(plainroot_state_transaction_commit_v1(transaction, &revision) ==
        PLAINROOT_STATE_ALREADY_CONSUMED);

  plainroot_state_snapshot *current = NULL;
  CHECK(plainroot_state_store_acquire_snapshot_v1(store, &current) ==
        PLAINROOT_STATE_OK);
  value = (plainroot_state_value_v1){0};
  value.struct_size = sizeof(value);
  CHECK(plainroot_state_snapshot_get_v1(current, key, &value) ==
        PLAINROOT_STATE_OK);
  CHECK(value.type == PLAINROOT_STATE_VALUE_BOOL && value.as.boolean == 1);
  value = (plainroot_state_value_v1){0};
  value.struct_size = sizeof(value);
  CHECK(plainroot_state_snapshot_get_v1(current, label_key, &value) ==
        PLAINROOT_STATE_OK);
  CHECK(value.type == PLAINROOT_STATE_VALUE_TEXT);
  CHECK(value.as.text.size == 5);
  CHECK(memcmp(value.as.text.data, "hello", 5) == 0);

  CHECK(plainroot_state_store_close_v1(store) == PLAINROOT_STATE_OK);
  CHECK(plainroot_state_store_close_v1(store) == PLAINROOT_STATE_OK);
  CHECK(plainroot_state_snapshot_get_v1(initial, key, &value) ==
        PLAINROOT_STATE_NOT_SET);

  plainroot_state_transaction_release_v1(transaction);
  plainroot_state_snapshot_release_v1(current);
  plainroot_state_snapshot_release_v1(initial);
  plainroot_state_store_release_v1(store);

  plainroot_state_store_options_v1 old_options = {0};
  old_options.struct_size =
      (uint32_t)offsetof(plainroot_state_store_options_v1,
                         maximum_subscriptions);
  old_options.maximum_keys = 2;
  plainroot_state_store *stage_store = NULL;
  CHECK(plainroot_state_store_create_v1(definitions, 2, &old_options,
                                        &stage_store) == PLAINROOT_STATE_OK);
  CHECK(stage_store != NULL);

  plainroot_state_key_v1 stage_enabled = {0};
  CHECK(plainroot_state_store_get_key_v1(stage_store, "enabled", 7,
                                         &stage_enabled) == PLAINROOT_STATE_OK);
  update_context update = {
      .store = stage_store,
      .key = stage_enabled,
      .transform_calls = 0,
      .nested_result = PLAINROOT_STATE_OK,
  };
  uint64_t stage_revision = 0;
  CHECK(plainroot_state_store_update_v1(stage_store, update_transform, NULL,
                                        update_check, &update,
                                        &stage_revision) == PLAINROOT_STATE_OK);
  CHECK(stage_revision == 1 && update.transform_calls == 1);
  CHECK(update.nested_result == PLAINROOT_STATE_REENTRANT_OPERATION);

  observer_context observer = {0};
  plainroot_state_subscription_options_v1 subscription_options = {0};
  subscription_options.struct_size = sizeof(subscription_options);
  subscription_options.keys = &stage_enabled;
  subscription_options.key_count = 1;
  subscription_options.reaction = observer_reaction;
  subscription_options.context = &observer;
  subscription_options.destroy_context = observer_destroy;
  plainroot_state_subscription *subscription = NULL;
  plainroot_state_snapshot *registered_at = NULL;
  CHECK(plainroot_state_store_subscribe_and_snapshot_v1(
            stage_store, &subscription_options, &subscription,
            &registered_at) == PLAINROOT_STATE_OK);
  CHECK(registered_at != NULL && subscription != NULL);
  CHECK(plainroot_state_snapshot_revision_v1(registered_at, &stage_revision) ==
        PLAINROOT_STATE_OK);
  CHECK(stage_revision == 1);

  plainroot_state_snapshot *stage_base = NULL;
  CHECK(plainroot_state_store_acquire_snapshot_v1(stage_store, &stage_base) ==
        PLAINROOT_STATE_OK);
  plainroot_state_transaction *stage_transaction = NULL;
  CHECK(plainroot_state_transaction_begin_v1(stage_base, &stage_transaction) ==
        PLAINROOT_STATE_OK);
  plainroot_state_value_v1 enabled_value = {0};
  enabled_value.struct_size = sizeof(enabled_value);
  enabled_value.type = PLAINROOT_STATE_VALUE_BOOL;
  enabled_value.as.boolean = 1;
  CHECK(plainroot_state_transaction_set_v1(stage_transaction, stage_enabled,
                                           &enabled_value) ==
        PLAINROOT_STATE_OK);
  CHECK(plainroot_state_transaction_commit_v1(stage_transaction,
                                              &stage_revision) ==
        PLAINROOT_STATE_OK);
  CHECK(stage_revision == 2);
  plainroot_state_dispatch_report_v1 dispatch_report = {0};
  dispatch_report.struct_size = sizeof(dispatch_report);
  CHECK(plainroot_state_store_dispatch_v1(stage_store, 4, &dispatch_report) ==
        PLAINROOT_STATE_OK);
  CHECK(dispatch_report.batches_processed == 1 &&
        dispatch_report.work_remaining == 0);
  CHECK(observer.calls == 1 && observer.revision == 2);
  CHECK(plainroot_state_subscription_unsubscribe_v1(stage_store,
                                                     subscription) ==
        PLAINROOT_STATE_OK);
  CHECK(observer.destroyed == 1);

  plainroot_state_transaction_release_v1(stage_transaction);
  plainroot_state_snapshot_release_v1(stage_base);
  plainroot_state_snapshot_release_v1(registered_at);
  plainroot_state_subscription_release_v1(subscription);
  CHECK(plainroot_state_store_close_v1(stage_store) == PLAINROOT_STATE_OK);
  plainroot_state_store_release_v1(stage_store);
  puts("C API tests passed");
  return 0;
}
