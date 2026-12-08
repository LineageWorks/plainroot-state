/**
 * @file
 * @brief Typed form fields, validation state, and submission and change reporting.
 *
 * The form tracks draft, validation, and submission state for typed fields.
 * The caller owns application validation and decides which candidate values
 * to accept.
 */

#ifndef PLAINROOT_STATE_FORM_H
#define PLAINROOT_STATE_FORM_H

#include <plainroot/state/export.h>
#include <plainroot/state/state.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PLAINROOT_STATE_FORM_DEFAULT_MAX_FIELDS 256u
#define PLAINROOT_STATE_FORM_DEFAULT_MAX_TEXT_BYTES (1024u * 1024u)
#define PLAINROOT_STATE_FORM_DEFAULT_MAX_TOTAL_BYTES (16u * 1024u * 1024u)
#define PLAINROOT_STATE_FORM_DEFAULT_MAX_DIAGNOSTICS 32u

typedef enum plainroot_state_form_validation_state_v1 {
  PLAINROOT_STATE_FORM_UNVALIDATED = 0,
  PLAINROOT_STATE_FORM_PENDING = 1,
  PLAINROOT_STATE_FORM_VALID = 2,
  PLAINROOT_STATE_FORM_INVALID = 3,
} plainroot_state_form_validation_state_v1;

typedef struct plainroot_state_form_field_definition_v1 {
  uint32_t struct_size;
  const char *name;
  size_t name_size;
  const char *initial_value;
  size_t initial_value_size;
  /** If absent, the initial raw text is also the accepted text value. */
  uint8_t has_initial_accepted_value;
  plainroot_state_value_v1 initial_accepted_value;
} plainroot_state_form_field_definition_v1;

typedef struct plainroot_state_form_options_v1 {
  uint32_t struct_size;
  /** Zero selects the documented defaults. */
  uint32_t maximum_fields;
  uint32_t maximum_text_bytes;
  uint64_t maximum_total_bytes;
  uint32_t maximum_diagnostics_per_field;
} plainroot_state_form_options_v1;

typedef struct plainroot_state_form plainroot_state_form;
typedef struct plainroot_state_form_snapshot plainroot_state_form_snapshot;

typedef struct plainroot_state_form_diagnostic_v1 {
  uint32_t struct_size;
  /** Borrowed from the retained form snapshot. */
  const char *code;
  size_t code_size;
  const char *message;
  size_t message_size;
} plainroot_state_form_diagnostic_v1;

typedef struct plainroot_state_form_field_v1 {
  uint32_t struct_size;
  /** All text pointers are borrowed from the retained form snapshot. */
  const char *name;
  size_t name_size;
  const char *baseline;
  size_t baseline_size;
  const char *draft;
  size_t draft_size;
  uint8_t touched;
  uint8_t dirty;
  /** accepted_value is the current baseline value; parsed_value is present
   * only after a successful validation of the current draft. dirty is true
   * when raw text differs from baseline or a valid parsed value differs from
   * the accepted typed value. */
  uint8_t has_accepted_value;
  plainroot_state_value_v1 accepted_value;
  uint8_t has_parsed_value;
  plainroot_state_value_v1 parsed_value;
  plainroot_state_form_validation_state_v1 validation_state;
  uint64_t generation;
  uint32_t diagnostic_count;
} plainroot_state_form_field_v1;

PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_create_v1(
    const plainroot_state_form_field_definition_v1 *definitions,
    size_t definition_count,
    const plainroot_state_form_options_v1 *options,
    plainroot_state_form **output);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_retain_v1(plainroot_state_form *form);
PLAINROOT_STATE_API void
plainroot_state_form_release_v1(plainroot_state_form *form);

/** set_draft copies UTF-8 text. mark_touched is 0 or 1. A changed draft
 * invalidates prior validation work and advances the field generation. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_set_draft_v1(
    plainroot_state_form *form, const char *field, size_t field_size,
    const char *draft, size_t draft_size, uint8_t mark_touched,
    uint64_t *generation);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_set_touched_v1(
    plainroot_state_form *form, const char *field, size_t field_size,
    uint8_t touched);
/** Every validation attempt gets a distinct generation. After beginning,
 * acquire a form snapshot and use the field draft only if its generation
 * matches the returned token and its state is PENDING. If another thread
 * edits between these calls, retry; later edits make completion stale. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_begin_validation_v1(
    plainroot_state_form *form, const char *field, size_t field_size,
    uint64_t *generation);
/** A valid result has no diagnostics. An invalid result has at least one.
 * parsed_value may be null for valid text-only fields; in that case the raw
 * draft is used as the parsed value. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_complete_validation_v1(
    plainroot_state_form *form, const char *field, size_t field_size,
    uint64_t generation, uint8_t valid,
    const plainroot_state_value_v1 *parsed_value,
    const plainroot_state_form_diagnostic_v1 *diagnostics,
    size_t diagnostic_count, uint8_t *applied);
/** Clears validation output and invalidates in-flight validation while keeping
 * the current draft, baseline, and touched state. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_clear_validation_v1(
    plainroot_state_form *form, const char *field, size_t field_size);
/** Accept copies valid drafts into their baselines. Reset restores the latest
 * accepted baselines and invalidates outstanding validation generations. */
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_accept_v1(plainroot_state_form *form);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_reset_v1(plainroot_state_form *form);

PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_snapshot_acquire_v1(
    const plainroot_state_form *form,
    plainroot_state_form_snapshot **output);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_snapshot_retain_v1(
    plainroot_state_form_snapshot *snapshot);
PLAINROOT_STATE_API void
plainroot_state_form_snapshot_release_v1(
    plainroot_state_form_snapshot *snapshot);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_snapshot_revision_v1(
    const plainroot_state_form_snapshot *snapshot, uint64_t *revision);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_snapshot_field_count_v1(
    const plainroot_state_form_snapshot *snapshot, size_t *count);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_snapshot_field_v1(
    const plainroot_state_form_snapshot *snapshot, size_t index,
    plainroot_state_form_field_v1 *field);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_snapshot_diagnostic_v1(
    const plainroot_state_form_snapshot *snapshot, size_t field_index,
    size_t diagnostic_index,
    plainroot_state_form_diagnostic_v1 *diagnostic);
PLAINROOT_STATE_API plainroot_state_result_v1
plainroot_state_form_snapshot_status_v1(
    const plainroot_state_form_snapshot *snapshot, uint8_t *dirty,
    uint8_t *valid, uint8_t *pending);

#ifdef __cplusplus
}
#endif

#endif
