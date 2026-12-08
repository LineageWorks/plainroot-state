/**
 * @file
 * @brief Typed state slots, subscriptions, atomic updates, and data binding.
 *
 * Store schemas are fixed at creation. Snapshots keep one immutable revision.
 * Transactions publish atomically when their base revision is current.
 * Subscription callbacks are delivered by explicit dispatch on the store's
 * creating thread.
 */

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
#define PLAINROOT_STATE_DEFAULT_MAX_SUBSCRIPTIONS 1024u
#define PLAINROOT_STATE_DEFAULT_MAX_PENDING_BATCHES 1024u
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
  PLAINROOT_STATE_REJECTED = 19,
  PLAINROOT_STATE_IGNORED = 20,
  PLAINROOT_STATE_WRONG_THREAD = 21,
  PLAINROOT_STATE_REENTRANT_OPERATION = 22,
  PLAINROOT_STATE_CALLBACK_FAILED = 23,
  PLAINROOT_STATE_WAKEUP_FAILED = 24,
  PLAINROOT_STATE_SEALED = 25,
  PLAINROOT_STATE_STALE = 26,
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

/** A key is a copyable value. Its schema_id prevents accidental use with a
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
      /** Text is UTF-8. In snapshot reads this pointer is borrowed from the
       * snapshot and remains valid until that snapshot is released. */
      const char *data;
      size_t size;
    } text;
  } as;
} plainroot_state_value_v1;

typedef struct plainroot_state_store_options_v1 {
  uint32_t struct_size;
  /** Zero selects the documented library default. */
  uint32_t maximum_keys;
  uint32_t maximum_text_bytes;
  uint64_t maximum_snapshot_bytes;
  /** Appended fields are optional when struct_size describes an older prefix. */
  uint32_t maximum_subscriptions;
  uint32_t maximum_pending_batches;
} plainroot_state_store_options_v1;

typedef struct plainroot_state_store plainroot_state_store;
typedef struct plainroot_state_snapshot plainroot_state_snapshot;
typedef struct plainroot_state_transaction plainroot_state_transaction;
typedef struct plainroot_state_change_batch plainroot_state_change_batch;
typedef struct plainroot_state_subscription plainroot_state_subscription;

typedef plainroot_state_result_v1 (*plainroot_state_transform_fn_v1)(
    /** Borrowed for this call; retain it if it must outlive the callback. */
    const plainroot_state_snapshot *base,
    /** Borrowed mutable draft. Do not release this callback argument. */
    plainroot_state_transaction *draft, void *context);
typedef plainroot_state_result_v1 (*plainroot_state_normalizer_fn_v1)(
    /** Borrowed mutable draft. Do not release this callback argument. */
    plainroot_state_transaction *draft, void *context);
typedef plainroot_state_result_v1 (*plainroot_state_check_fn_v1)(
    /** Borrowed sealed draft. Do not release this callback argument. */
    const plainroot_state_transaction *draft, void *context);

typedef plainroot_state_result_v1 (*plainroot_state_selector_fn_v1)(
    /** Borrowed for this callback; retain it to keep the batch. */
    const plainroot_state_change_batch *batch, uint8_t *selected,
    void *context);
typedef plainroot_state_result_v1 (*plainroot_state_filter_fn_v1)(
    /** Borrowed for this callback; retain it to keep the batch. */
    const plainroot_state_change_batch *batch, uint8_t *accepted,
    void *context);
typedef plainroot_state_result_v1 (*plainroot_state_reaction_fn_v1)(
    /** Borrowed for this callback; retain it to keep the batch. */
    const plainroot_state_change_batch *batch, void *context);
typedef void (*plainroot_state_context_destroy_fn_v1)(void *context);
/** Wakeups run on the thread committing the change and should only signal work. */
typedef plainroot_state_result_v1 (*plainroot_state_wakeup_fn_v1)(
    void *context);

typedef struct plainroot_state_subscription_options_v1 {
  uint32_t struct_size;
  /** An empty list subscribes to every key in the schema. */
  const plainroot_state_key_v1 *keys;
  size_t key_count;
  plainroot_state_selector_fn_v1 selector;
  plainroot_state_filter_fn_v1 filter;
  plainroot_state_reaction_fn_v1 reaction;
  void *context;
  /** If non-null, ownership transfers only after subscription succeeds. */
  plainroot_state_context_destroy_fn_v1 destroy_context;
} plainroot_state_subscription_options_v1;

typedef struct plainroot_state_dispatch_report_v1 {
  uint32_t struct_size;
  uint32_t batches_processed;
  uint32_t callbacks_failed;
  uint32_t work_remaining;
} plainroot_state_dispatch_report_v1;

PLAINROOT_STATE_API uint32_t plainroot_state_abi_version_v1(void);
PLAINROOT_STATE_API const char *plainroot_state_result_name_v1(
    plainroot_state_result_v1 result);

/** Definitions are copied at creation. A schema is immutable, values start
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
/** Close is idempotent and prevents future commits. Retained snapshots remain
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
/** Owner-thread operation. The context is borrowed until the hook is replaced
 * or cleared and all in-flight calls have returned. Clearing is permitted
 * after close; installing a hook on a closed store is not. A failed wakeup
 * does not roll back an already published commit. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_store_set_wakeup_v1(
    plainroot_state_store *store, plainroot_state_wakeup_fn_v1 wakeup,
    void *context);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_store_subscribe_v1(
    plainroot_state_store *store,
    const plainroot_state_subscription_options_v1 *options,
    plainroot_state_subscription **subscription);
/** Registration and snapshot acquisition are atomic with respect to commits. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_store_subscribe_and_snapshot_v1(
    plainroot_state_store *store,
    const plainroot_state_subscription_options_v1 *options,
    plainroot_state_subscription **subscription,
    plainroot_state_snapshot **snapshot);
/** Dispatch, discard, registration, and unsubscribe use the store's creation
 * thread. Dispatch processes only batches queued when it starts, up to the
 * requested budget. work_remaining is 0 or 1. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_store_dispatch_v1(
    plainroot_state_store *store, uint32_t maximum_batches,
    plainroot_state_dispatch_report_v1 *report);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_store_discard_notifications_v1(
    plainroot_state_store *store, uint32_t *discarded_batches);

PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_snapshot_retain_v1(plainroot_state_snapshot *snapshot);
PLAINROOT_STATE_API void
plainroot_state_snapshot_release_v1(plainroot_state_snapshot *snapshot);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_snapshot_revision_v1(
    const plainroot_state_snapshot *snapshot, uint64_t *revision);
/** Returns NOT_SET for a declared key without a value. The output struct_size
 * must be initialized to sizeof(plainroot_state_value_v1). */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_snapshot_get_v1(
    const plainroot_state_snapshot *snapshot, plainroot_state_key_v1 key,
    plainroot_state_value_v1 *output);

PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_transaction_begin_v1(
    const plainroot_state_snapshot *snapshot,
    plainroot_state_transaction **output);
/** A transaction has one owner thread and must not be accessed concurrently.
 * Set copies text bytes. An unset edit removes the value at commit. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_transaction_set_v1(
    plainroot_state_transaction *transaction, plainroot_state_key_v1 key,
    const plainroot_state_value_v1 *value);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_transaction_unset_v1(
    plainroot_state_transaction *transaction, plainroot_state_key_v1 key);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_transaction_get_v1(
    const plainroot_state_transaction *transaction,
    plainroot_state_key_v1 key, plainroot_state_value_v1 *output);
/** A valid commit attempt consumes the transaction on success or failure.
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

/** The callback pipeline runs once outside store locks. A transform may return
 * IGNORED to cancel without committing. A check may return REJECTED. Callback
 * arguments are borrowed and must not be released. C callbacks must not throw. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_store_update_v1(
    const plainroot_state_store *store,
    plainroot_state_transform_fn_v1 transform,
    plainroot_state_normalizer_fn_v1 normalizer,
    plainroot_state_check_fn_v1 check, void *context, uint64_t *revision);

PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_subscription_retain_v1(
    plainroot_state_subscription *subscription);
PLAINROOT_STATE_API void
plainroot_state_subscription_release_v1(
    plainroot_state_subscription *subscription);
/** Unsubscribe on the dispatcher owner thread. Its destroy callback is deferred
 * until any in-progress invocation on that thread returns. Unsubscribe active
 * subscriptions before releasing the store. Releasing a subscription handle
 * alone does not unsubscribe it. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_subscription_unsubscribe_v1(
    plainroot_state_store *store,
    plainroot_state_subscription *subscription);

PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_change_batch_retain_v1(
    plainroot_state_change_batch *batch);
PLAINROOT_STATE_API void
plainroot_state_change_batch_release_v1(
    plainroot_state_change_batch *batch);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_change_batch_revision_v1(
    const plainroot_state_change_batch *batch, uint64_t *revision);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_change_batch_key_count_v1(
    const plainroot_state_change_batch *batch, size_t *key_count);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_change_batch_key_v1(
    const plainroot_state_change_batch *batch, size_t index,
    plainroot_state_key_v1 *key);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_change_batch_before_snapshot_v1(
    const plainroot_state_change_batch *batch,
    plainroot_state_snapshot **snapshot);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_change_batch_after_snapshot_v1(
    const plainroot_state_change_batch *batch,
    plainroot_state_snapshot **snapshot);

#ifdef __cplusplus
}
#endif

#endif
