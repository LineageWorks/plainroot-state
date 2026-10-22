#include <plainroot/state/state.h>

#include <stdio.h>
#include <string.h>

#define CHECK(condition) \
  do { \
    if (!(condition)) { \
      fprintf(stderr, "c-api-test:%d: %s\n", __LINE__, #condition); \
      return 1; \
    } \
  } while (0)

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
  puts("C API tests passed");
  return 0;
}
