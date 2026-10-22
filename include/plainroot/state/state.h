#ifndef PLAINROOT_STATE_STATE_H
#define PLAINROOT_STATE_STATE_H

#include <plainroot/state/export.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PLAINROOT_STATE_DEFAULT_MAX_KEYS 4096u
#define PLAINROOT_STATE_DEFAULT_MAX_TEXT_BYTES (1024u * 1024u)
#define PLAINROOT_STATE_DEFAULT_MAX_SNAPSHOT_BYTES (16u * 1024u * 1024u)
#define PLAINROOT_STATE_MAX_KEY_NAME_BYTES 256u

typedef enum plainroot_state_result_v1 {
  PLAINROOT_STATE_OK = 0,
  PLAINROOT_STATE_UNCHANGED = 1,
  PLAINROOT_STATE_INVALID_ARGUMENT = 2,
  PLAINROOT_STATE_OUT_OF_MEMORY = 3,
  PLAINROOT_STATE_INTERNAL_ERROR = 4,
  PLAINROOT_STATE_INVALID_UTF8 = 5,
  PLAINROOT_STATE_DUPLICATE_KEY = 6,
  PLAINROOT_STATE_UNKNOWN_KEY = 7,
  PLAINROOT_STATE_INVALID_KEY = 8,
  PLAINROOT_STATE_WRONG_SCHEMA = 9,
  PLAINROOT_STATE_TYPE_MISMATCH = 10,
  PLAINROOT_STATE_NOT_SET = 11,
  PLAINROOT_STATE_CONFLICT = 12,
  PLAINROOT_STATE_CLOSED = 13,
  PLAINROOT_STATE_LIMIT_EXCEEDED = 14,
  PLAINROOT_STATE_REVISION_EXHAUSTED = 15,
  PLAINROOT_STATE_IDENTITY_EXHAUSTED = 16,
  PLAINROOT_STATE_ALREADY_CONSUMED = 17,
  PLAINROOT_STATE_NON_FINITE_NUMBER = 18,
} plainroot_state_result_v1;

typedef enum plainroot_state_value_type_v1 {
  PLAINROOT_STATE_VALUE_BOOL = 1,
  PLAINROOT_STATE_VALUE_I64 = 2,
  PLAINROOT_STATE_VALUE_U64 = 3,
  PLAINROOT_STATE_VALUE_F64 = 4,
  PLAINROOT_STATE_VALUE_TEXT = 5,
} plainroot_state_value_type_v1;

typedef struct plainroot_state_key_definition_v1 {
  uint32_t struct_size;
  const char *name;
  size_t name_size;
  plainroot_state_value_type_v1 type;
} plainroot_state_key_definition_v1;

/* A key is a copyable value. Its schema_id prevents accidental use with a
 * different store schema; index and type are validated on every operation. */
typedef struct plainroot_state_key_v1 {
  uint64_t schema_id;
  uint32_t index;
  plainroot_state_value_type_v1 type;
} plainroot_state_key_v1;

typedef struct plainroot_state_value_v1 {
  uint32_t struct_size;
  plainroot_state_value_type_v1 type;
  union {
    uint8_t boolean;
    int64_t i64;
    uint64_t u64;
    double f64;
    struct {
      /* Text is UTF-8. In snapshot reads this pointer is borrowed from the
       * snapshot and remains valid until that snapshot is released. */
      const char *data;
      size_t size;
    } text;
  } as;
} plainroot_state_value_v1;

typedef struct plainroot_state_store_options_v1 {
  uint32_t struct_size;
  /* Zero selects the documented library default. */
  uint32_t maximum_keys;
  uint32_t maximum_text_bytes;
  uint64_t maximum_snapshot_bytes;
} plainroot_state_store_options_v1;

typedef struct plainroot_state_store plainroot_state_store;
typedef struct plainroot_state_snapshot plainroot_state_snapshot;
typedef struct plainroot_state_transaction plainroot_state_transaction;

PLAINROOT_STATE_API uint32_t plainroot_state_abi_version_v1(void);
PLAINROOT_STATE_API const char *plainroot_state_result_name_v1(
    plainroot_state_result_v1 result);

/* Definitions are copied at creation. A schema is immutable, values start
 * unset, and names must be unique, nonempty UTF-8 without NUL bytes. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_store_create_v1(
    const plainroot_state_key_definition_v1 *definitions,
    size_t definition_count,
    const plainroot_state_store_options_v1 *options,
    plainroot_state_store **output);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_store_retain_v1(plainroot_state_store *store);
PLAINROOT_STATE_API void
plainroot_state_store_release_v1(plainroot_state_store *store);
/* Close is idempotent and prevents future commits. Retained snapshots remain
 * readable. Releasing a handle does not implicitly close other retained users. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_store_close_v1(plainroot_state_store *store);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_store_get_key_v1(
    const plainroot_state_store *store, const char *name, size_t name_size,
    plainroot_state_key_v1 *output);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_store_acquire_snapshot_v1(
    const plainroot_state_store *store, plainroot_state_snapshot **output);

PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_snapshot_retain_v1(plainroot_state_snapshot *snapshot);
PLAINROOT_STATE_API void
plainroot_state_snapshot_release_v1(plainroot_state_snapshot *snapshot);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_snapshot_revision_v1(
    const plainroot_state_snapshot *snapshot, uint64_t *revision);
/* Returns NOT_SET for a declared key without a value. The output struct_size
 * must be initialized to sizeof(plainroot_state_value_v1). */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_snapshot_get_v1(
    const plainroot_state_snapshot *snapshot, plainroot_state_key_v1 key,
    plainroot_state_value_v1 *output);

PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_transaction_begin_v1(
    const plainroot_state_snapshot *snapshot,
    plainroot_state_transaction **output);
/* A transaction has one owner thread and must not be accessed concurrently.
 * Set copies text bytes. An unset edit removes the value at commit. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_transaction_set_v1(
    plainroot_state_transaction *transaction, plainroot_state_key_v1 key,
    const plainroot_state_value_v1 *value);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_transaction_unset_v1(
    plainroot_state_transaction *transaction, plainroot_state_key_v1 key);
/* A valid commit attempt consumes the transaction on success or failure.
 * Conflicts are whole-store revision conflicts; callers explicitly retry from
 * a fresh snapshot. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_transaction_commit_v1(
    plainroot_state_transaction *transaction, uint64_t *revision);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_transaction_abort_v1(
    plainroot_state_transaction *transaction);
PLAINROOT_STATE_API void
plainroot_state_transaction_release_v1(
    plainroot_state_transaction *transaction);

#ifdef __cplusplus
}
#endif

#endif
