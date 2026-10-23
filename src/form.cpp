#include "internal.hpp"

#include <plainroot/state/form.h>

#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>

namespace {

using plainroot::state::detail::valid_utf8;
using plainroot::state::detail::Cell;
using plainroot::state::detail::make_cell;
using plainroot::state::detail::write_value;

struct FormDiagnosticData {
  std::string code;
  std::string message;
};

struct FormFieldData {
  std::string name;
  std::string baseline;
  std::string draft;
  Cell accepted_value = std::string{};
  std::optional<Cell> parsed_value;
  bool touched = false;
  plainroot_state_form_validation_state_v1 validation_state =
      PLAINROOT_STATE_FORM_UNVALIDATED;
  uint64_t generation = 0;
  std::vector<FormDiagnosticData> diagnostics;
};

struct FormLimits {
  uint32_t maximum_fields = PLAINROOT_STATE_FORM_DEFAULT_MAX_FIELDS;
  uint32_t maximum_text_bytes =
      PLAINROOT_STATE_FORM_DEFAULT_MAX_TEXT_BYTES;
  uint64_t maximum_total_bytes =
      PLAINROOT_STATE_FORM_DEFAULT_MAX_TOTAL_BYTES;
  uint32_t maximum_diagnostics_per_field =
      PLAINROOT_STATE_FORM_DEFAULT_MAX_DIAGNOSTICS;
};

struct FormData {
  mutable std::mutex mutex;
  std::vector<FormFieldData> fields;
  std::unordered_map<std::string, size_t> indexes;
  FormLimits limits;
  uint64_t revision = 0;
};

struct FormSnapshotData {
  uint64_t revision = 0;
  std::vector<FormFieldData> fields;
};

bool field_is_dirty(const FormFieldData& field) noexcept {
  return field.draft != field.baseline ||
         (field.parsed_value &&
          field.accepted_value != *field.parsed_value);
}

plainroot_state_result_v1 validate_text_argument(
    const char *data, size_t size, bool allow_empty = true) noexcept {
  if (data == nullptr && size != 0) return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (!allow_empty && size == 0) return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (data == nullptr) return PLAINROOT_STATE_OK;
  const std::string_view text(data, size);
  if (text.find('\0') != std::string_view::npos)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  return valid_utf8(text) ? PLAINROOT_STATE_OK : PLAINROOT_STATE_INVALID_UTF8;
}

bool total_bytes_fit(const std::vector<FormFieldData>& fields,
                     uint64_t maximum) noexcept {
  uint64_t total = 0;
  const auto add = [&total, maximum](size_t size) {
    if (size > maximum || total > maximum - size) return false;
    total += static_cast<uint64_t>(size);
    return true;
  };
  for (const FormFieldData& field : fields) {
    if (!add(field.name.size()) || !add(field.baseline.size()) ||
        !add(field.draft.size()))
      return false;
    if (const auto *text = std::get_if<std::string>(&field.accepted_value)) {
      if (!add(text->size())) return false;
    }
    if (field.parsed_value) {
      if (const auto *text = std::get_if<std::string>(&*field.parsed_value)) {
        if (!add(text->size())) return false;
      }
    }
    for (const FormDiagnosticData& diagnostic : field.diagnostics) {
      if (!add(diagnostic.code.size()) || !add(diagnostic.message.size()))
        return false;
    }
  }
  return true;
}

plainroot_state_result_v1 find_field(FormData& form, const char *name,
                                     size_t name_size, size_t& index) {
  const auto text_result = validate_text_argument(name, name_size, false);
  if (text_result != PLAINROOT_STATE_OK) return text_result;
  if (name_size > PLAINROOT_STATE_MAX_KEY_NAME_BYTES)
    return PLAINROOT_STATE_LIMIT_EXCEEDED;
  const auto found = form.indexes.find(std::string(name, name_size));
  if (found == form.indexes.end()) return PLAINROOT_STATE_UNKNOWN_KEY;
  index = found->second;
  return PLAINROOT_STATE_OK;
}

bool bump_generation(FormFieldData& field) noexcept {
  if (field.generation == std::numeric_limits<uint64_t>::max()) return false;
  ++field.generation;
  return true;
}

bool bump_revision(FormData& form) noexcept {
  if (form.revision == std::numeric_limits<uint64_t>::max()) return false;
  ++form.revision;
  return true;
}

bool form_is_dirty(const std::vector<FormFieldData>& fields) noexcept {
  for (const FormFieldData& field : fields) {
    if (field_is_dirty(field)) return true;
  }
  return false;
}

bool form_is_valid(const std::vector<FormFieldData>& fields) noexcept {
  for (const FormFieldData& field : fields) {
    if (field.validation_state != PLAINROOT_STATE_FORM_VALID ||
        !field.parsed_value)
      return false;
  }
  return true;
}

bool form_is_pending(const std::vector<FormFieldData>& fields) noexcept {
  for (const FormFieldData& field : fields) {
    if (field.validation_state == PLAINROOT_STATE_FORM_PENDING) return true;
  }
  return false;
}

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

template <typename Handle>
plainroot_state_result_v1 retain_handle(Handle *handle) noexcept {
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

}  // namespace

struct plainroot_state_form {
  std::atomic<uint64_t> references{1};
  std::shared_ptr<FormData> data;
};

struct plainroot_state_form_snapshot {
  std::atomic<uint64_t> references{1};
  std::shared_ptr<const FormSnapshotData> data;
};

extern "C" {

plainroot_state_result_v1 plainroot_state_form_create_v1(
    const plainroot_state_form_field_definition_v1 *definitions,
    size_t definition_count,
    const plainroot_state_form_options_v1 *options,
    plainroot_state_form **output) {
  if (output == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
  *output = nullptr;
  return guarded([&]() -> plainroot_state_result_v1 {
    if (definitions == nullptr || definition_count == 0)
      return PLAINROOT_STATE_INVALID_ARGUMENT;

    FormLimits limits;
    if (options != nullptr) {
      constexpr size_t required_options_size =
          offsetof(plainroot_state_form_options_v1, maximum_text_bytes) +
          sizeof(plainroot_state_form_options_v1::maximum_text_bytes);
      if (options->struct_size < required_options_size)
        return PLAINROOT_STATE_INVALID_ARGUMENT;
      if (options->maximum_fields != 0)
        limits.maximum_fields = options->maximum_fields;
      if (options->maximum_text_bytes != 0)
        limits.maximum_text_bytes = options->maximum_text_bytes;
      constexpr size_t total_bytes_size =
          offsetof(plainroot_state_form_options_v1, maximum_total_bytes) +
          sizeof(plainroot_state_form_options_v1::maximum_total_bytes);
      constexpr size_t diagnostics_size =
          offsetof(plainroot_state_form_options_v1,
                   maximum_diagnostics_per_field) +
          sizeof(plainroot_state_form_options_v1::maximum_diagnostics_per_field);
      if (options->struct_size >= total_bytes_size &&
          options->maximum_total_bytes != 0)
        limits.maximum_total_bytes = options->maximum_total_bytes;
      if (options->struct_size >= diagnostics_size &&
          options->maximum_diagnostics_per_field != 0)
        limits.maximum_diagnostics_per_field =
            options->maximum_diagnostics_per_field;
    }
    if (definition_count > limits.maximum_fields ||
        definition_count > std::numeric_limits<uint32_t>::max())
      return PLAINROOT_STATE_LIMIT_EXCEEDED;

    auto data = std::make_shared<FormData>();
    data->limits = limits;
    data->fields.reserve(definition_count);
    data->indexes.reserve(definition_count);
    for (size_t index = 0; index < definition_count; ++index) {
      const auto& definition = definitions[index];
      if (definition.struct_size <
          sizeof(plainroot_state_form_field_definition_v1))
        return PLAINROOT_STATE_INVALID_ARGUMENT;
      if (definition.has_initial_accepted_value > 1)
        return PLAINROOT_STATE_INVALID_ARGUMENT;
      const auto name_result = validate_text_argument(
          definition.name, definition.name_size, false);
      if (name_result != PLAINROOT_STATE_OK) return name_result;
      const auto initial_result = validate_text_argument(
          definition.initial_value, definition.initial_value_size);
      if (initial_result != PLAINROOT_STATE_OK) return initial_result;
      if (definition.name_size > PLAINROOT_STATE_MAX_KEY_NAME_BYTES ||
          definition.initial_value_size > limits.maximum_text_bytes)
        return PLAINROOT_STATE_LIMIT_EXCEEDED;
      FormFieldData field;
      field.name.assign(definition.name, definition.name_size);
      if (definition.initial_value_size != 0)
        field.baseline.assign(definition.initial_value,
                              definition.initial_value_size);
      field.draft = field.baseline;
      if (definition.has_initial_accepted_value != 0) {
        if (definition.initial_accepted_value.struct_size <
            sizeof(plainroot_state_value_v1))
          return PLAINROOT_STATE_INVALID_ARGUMENT;
        const auto accepted_result = make_cell(
            definition.initial_accepted_value, limits.maximum_text_bytes,
            field.accepted_value);
        if (accepted_result != PLAINROOT_STATE_OK) return accepted_result;
      } else {
        field.accepted_value = field.baseline;
      }
      const auto [iterator, inserted] =
          data->indexes.emplace(field.name, index);
      (void)iterator;
      if (!inserted) return PLAINROOT_STATE_DUPLICATE_KEY;
      data->fields.push_back(std::move(field));
    }
    if (!total_bytes_fit(data->fields, limits.maximum_total_bytes))
      return PLAINROOT_STATE_LIMIT_EXCEEDED;

    auto handle = std::make_unique<plainroot_state_form>();
    handle->data = std::move(data);
    *output = handle.release();
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_form_retain_v1(
    plainroot_state_form *form) {
  return retain_handle(form);
}

void plainroot_state_form_release_v1(plainroot_state_form *form) {
  if (form != nullptr &&
      form->references.fetch_sub(1, std::memory_order_acq_rel) == 1)
    delete form;
}

plainroot_state_result_v1 plainroot_state_form_set_draft_v1(
    plainroot_state_form *form, const char *field_name, size_t field_size,
    const char *draft, size_t draft_size, uint8_t mark_touched,
    uint64_t *generation) {
  if (form == nullptr || generation == nullptr || mark_touched > 1)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  const auto draft_result = validate_text_argument(draft, draft_size);
  if (draft_result != PLAINROOT_STATE_OK) return draft_result;
  return guarded([&]() -> plainroot_state_result_v1 {
    std::lock_guard lock(form->data->mutex);
    size_t index = 0;
    const auto lookup = find_field(*form->data, field_name, field_size, index);
    if (lookup != PLAINROOT_STATE_OK) return lookup;
    if (draft_size > form->data->limits.maximum_text_bytes)
      return PLAINROOT_STATE_LIMIT_EXCEEDED;
    auto candidate = form->data->fields;
    FormFieldData& updated = candidate[index];
    const std::string_view value(draft == nullptr ? "" : draft, draft_size);
    const bool text_changed = updated.draft != value;
    const bool touch_changed = mark_touched != 0 && !updated.touched;
    if (!text_changed && !touch_changed) {
      *generation = updated.generation;
      return PLAINROOT_STATE_UNCHANGED;
    }
    if (text_changed) {
      if (!bump_generation(updated)) return PLAINROOT_STATE_REVISION_EXHAUSTED;
      updated.draft.assign(value);
      updated.validation_state = PLAINROOT_STATE_FORM_UNVALIDATED;
      updated.diagnostics.clear();
      updated.parsed_value.reset();
    }
    if (mark_touched != 0) updated.touched = true;
    if (!total_bytes_fit(candidate, form->data->limits.maximum_total_bytes))
      return PLAINROOT_STATE_LIMIT_EXCEEDED;
    if (!bump_revision(*form->data))
      return PLAINROOT_STATE_REVISION_EXHAUSTED;
    form->data->fields.swap(candidate);
    *generation = form->data->fields[index].generation;
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_form_set_touched_v1(
    plainroot_state_form *form, const char *field_name, size_t field_size,
    uint8_t touched) {
  if (form == nullptr || touched > 1) return PLAINROOT_STATE_INVALID_ARGUMENT;
  return guarded([&]() -> plainroot_state_result_v1 {
    std::lock_guard lock(form->data->mutex);
    size_t index = 0;
    const auto lookup = find_field(*form->data, field_name, field_size, index);
    if (lookup != PLAINROOT_STATE_OK) return lookup;
    auto& item = form->data->fields[index];
    if (item.touched == (touched != 0)) return PLAINROOT_STATE_UNCHANGED;
    if (!bump_revision(*form->data))
      return PLAINROOT_STATE_REVISION_EXHAUSTED;
    item.touched = touched != 0;
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_form_begin_validation_v1(
    plainroot_state_form *form, const char *field_name, size_t field_size,
    uint64_t *generation) {
  if (form == nullptr || generation == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  return guarded([&]() -> plainroot_state_result_v1 {
    std::lock_guard lock(form->data->mutex);
    size_t index = 0;
    const auto lookup = find_field(*form->data, field_name, field_size, index);
    if (lookup != PLAINROOT_STATE_OK) return lookup;
    auto& item = form->data->fields[index];
    if (item.generation == std::numeric_limits<uint64_t>::max())
      return PLAINROOT_STATE_REVISION_EXHAUSTED;
    if (!bump_revision(*form->data))
      return PLAINROOT_STATE_REVISION_EXHAUSTED;
    ++item.generation;
    item.validation_state = PLAINROOT_STATE_FORM_PENDING;
    item.diagnostics.clear();
    item.parsed_value.reset();
    *generation = item.generation;
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_form_complete_validation_v1(
    plainroot_state_form *form, const char *field_name, size_t field_size,
    uint64_t generation, uint8_t valid,
    const plainroot_state_value_v1 *parsed_value,
    const plainroot_state_form_diagnostic_v1 *diagnostics,
    size_t diagnostic_count, uint8_t *applied) {
  if (form == nullptr || applied == nullptr || valid > 1 ||
      (diagnostic_count != 0 && diagnostics == nullptr))
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *applied = 0;
  return guarded([&]() -> plainroot_state_result_v1 {
    if ((valid != 0 && diagnostic_count != 0) ||
        (valid == 0 && diagnostic_count == 0))
      return PLAINROOT_STATE_INVALID_ARGUMENT;
    if (valid == 0 && parsed_value != nullptr)
      return PLAINROOT_STATE_INVALID_ARGUMENT;

    std::lock_guard lock(form->data->mutex);
    size_t index = 0;
    const auto lookup = find_field(*form->data, field_name, field_size, index);
    if (lookup != PLAINROOT_STATE_OK) return lookup;
    FormFieldData& current = form->data->fields[index];
    if (current.generation != generation ||
        current.validation_state != PLAINROOT_STATE_FORM_PENDING)
      return PLAINROOT_STATE_STALE;
    if (diagnostic_count >
        form->data->limits.maximum_diagnostics_per_field)
      return PLAINROOT_STATE_LIMIT_EXCEEDED;
    if (diagnostic_count > form->data->limits.maximum_total_bytes /
                               sizeof(FormDiagnosticData))
      return PLAINROOT_STATE_LIMIT_EXCEEDED;
    std::vector<FormDiagnosticData> copied;
    copied.reserve(diagnostic_count);
    for (size_t diagnostic_index = 0; diagnostic_index < diagnostic_count;
         ++diagnostic_index) {
      const auto& diagnostic = diagnostics[diagnostic_index];
      if (diagnostic.struct_size <
          sizeof(plainroot_state_form_diagnostic_v1))
        return PLAINROOT_STATE_INVALID_ARGUMENT;
      const auto code_result = validate_text_argument(
          diagnostic.code, diagnostic.code_size, false);
      if (code_result != PLAINROOT_STATE_OK) return code_result;
      const auto message_result = validate_text_argument(
          diagnostic.message, diagnostic.message_size);
      if (message_result != PLAINROOT_STATE_OK) return message_result;
      if (diagnostic.code_size > form->data->limits.maximum_text_bytes ||
          diagnostic.message_size > form->data->limits.maximum_text_bytes)
        return PLAINROOT_STATE_LIMIT_EXCEEDED;
      FormDiagnosticData value;
      value.code.assign(diagnostic.code, diagnostic.code_size);
      if (diagnostic.message_size != 0)
        value.message.assign(diagnostic.message, diagnostic.message_size);
      copied.push_back(std::move(value));
    }

    auto candidate = form->data->fields;
    FormFieldData& updated = candidate[index];
    updated.validation_state = valid != 0 ? PLAINROOT_STATE_FORM_VALID
                                          : PLAINROOT_STATE_FORM_INVALID;
    updated.diagnostics = std::move(copied);
    if (valid != 0) {
      Cell parsed;
      if (parsed_value != nullptr) {
        if (parsed_value->struct_size < sizeof(plainroot_state_value_v1))
          return PLAINROOT_STATE_INVALID_ARGUMENT;
        const auto parse_result = make_cell(
            *parsed_value, form->data->limits.maximum_text_bytes, parsed);
        if (parse_result != PLAINROOT_STATE_OK) return parse_result;
      } else {
        parsed = updated.draft;
      }
      updated.parsed_value = std::move(parsed);
    } else {
      updated.parsed_value.reset();
    }
    for (const auto& diagnostic : updated.diagnostics) {
      if (diagnostic.code.size() > form->data->limits.maximum_text_bytes ||
          diagnostic.message.size() >
              form->data->limits.maximum_text_bytes)
        return PLAINROOT_STATE_LIMIT_EXCEEDED;
    }
    if (!total_bytes_fit(candidate, form->data->limits.maximum_total_bytes))
      return PLAINROOT_STATE_LIMIT_EXCEEDED;
    if (!bump_revision(*form->data))
      return PLAINROOT_STATE_REVISION_EXHAUSTED;
    form->data->fields.swap(candidate);
    *applied = 1;
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_form_clear_validation_v1(
    plainroot_state_form *form, const char *field_name, size_t field_size) {
  if (form == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
  return guarded([&]() -> plainroot_state_result_v1 {
    std::lock_guard lock(form->data->mutex);
    size_t index = 0;
    const auto lookup = find_field(*form->data, field_name, field_size, index);
    if (lookup != PLAINROOT_STATE_OK) return lookup;
    const auto& current = form->data->fields[index];
    if (current.validation_state == PLAINROOT_STATE_FORM_UNVALIDATED &&
        current.diagnostics.empty() && !current.parsed_value)
      return PLAINROOT_STATE_UNCHANGED;
    auto candidate = form->data->fields;
    auto& updated = candidate[index];
    if (!bump_generation(updated))
      return PLAINROOT_STATE_REVISION_EXHAUSTED;
    updated.validation_state = PLAINROOT_STATE_FORM_UNVALIDATED;
    updated.diagnostics.clear();
    updated.parsed_value.reset();
    if (!bump_revision(*form->data))
      return PLAINROOT_STATE_REVISION_EXHAUSTED;
    form->data->fields.swap(candidate);
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_form_accept_v1(
    plainroot_state_form *form) {
  if (form == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
  return guarded([&]() -> plainroot_state_result_v1 {
    std::lock_guard lock(form->data->mutex);
    if (!form_is_valid(form->data->fields)) return PLAINROOT_STATE_REJECTED;
    bool changed = false;
    for (const auto& item : form->data->fields)
      changed = changed || field_is_dirty(item) || item.touched;
    if (!changed) return PLAINROOT_STATE_UNCHANGED;
    auto candidate = form->data->fields;
    for (auto& item : candidate) {
      if (field_is_dirty(item) || item.touched) {
        if (!bump_generation(item))
          return PLAINROOT_STATE_REVISION_EXHAUSTED;
        item.baseline = item.draft;
        if (!item.parsed_value)
          return PLAINROOT_STATE_INTERNAL_ERROR;
        item.accepted_value = *item.parsed_value;
        item.touched = false;
      }
    }
    if (!total_bytes_fit(candidate, form->data->limits.maximum_total_bytes))
      return PLAINROOT_STATE_LIMIT_EXCEEDED;
    if (!bump_revision(*form->data))
      return PLAINROOT_STATE_REVISION_EXHAUSTED;
    form->data->fields.swap(candidate);
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_form_reset_v1(
    plainroot_state_form *form) {
  if (form == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
  return guarded([&]() -> plainroot_state_result_v1 {
    std::lock_guard lock(form->data->mutex);
    bool changed = false;
    for (const auto& item : form->data->fields) {
      changed = changed || item.draft != item.baseline || item.touched ||
                item.validation_state != PLAINROOT_STATE_FORM_UNVALIDATED ||
                !item.diagnostics.empty();
    }
    if (!changed) return PLAINROOT_STATE_UNCHANGED;
    auto candidate = form->data->fields;
    for (auto& item : candidate) {
      if (item.draft != item.baseline || item.touched ||
          item.validation_state != PLAINROOT_STATE_FORM_UNVALIDATED ||
          !item.diagnostics.empty()) {
        if (!bump_generation(item))
          return PLAINROOT_STATE_REVISION_EXHAUSTED;
        item.draft = item.baseline;
        item.touched = false;
        item.validation_state = PLAINROOT_STATE_FORM_UNVALIDATED;
        item.diagnostics.clear();
        item.parsed_value.reset();
      }
    }
    if (!bump_revision(*form->data))
      return PLAINROOT_STATE_REVISION_EXHAUSTED;
    form->data->fields.swap(candidate);
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_form_snapshot_acquire_v1(
    const plainroot_state_form *form,
    plainroot_state_form_snapshot **output) {
  if (output == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
  *output = nullptr;
  if (form == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
  return guarded([&]() -> plainroot_state_result_v1 {
    auto data = std::make_shared<FormSnapshotData>();
    {
      std::lock_guard lock(form->data->mutex);
      data->revision = form->data->revision;
      data->fields = form->data->fields;
    }
    auto handle = std::make_unique<plainroot_state_form_snapshot>();
    handle->data = std::move(data);
    *output = handle.release();
    return PLAINROOT_STATE_OK;
  });
}

plainroot_state_result_v1 plainroot_state_form_snapshot_retain_v1(
    plainroot_state_form_snapshot *snapshot) {
  return retain_handle(snapshot);
}

void plainroot_state_form_snapshot_release_v1(
    plainroot_state_form_snapshot *snapshot) {
  if (snapshot != nullptr &&
      snapshot->references.fetch_sub(1, std::memory_order_acq_rel) == 1)
    delete snapshot;
}

plainroot_state_result_v1 plainroot_state_form_snapshot_revision_v1(
    const plainroot_state_form_snapshot *snapshot, uint64_t *revision) {
  if (snapshot == nullptr || revision == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *revision = snapshot->data->revision;
  return PLAINROOT_STATE_OK;
}

plainroot_state_result_v1 plainroot_state_form_snapshot_field_count_v1(
    const plainroot_state_form_snapshot *snapshot, size_t *count) {
  if (snapshot == nullptr || count == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *count = snapshot->data->fields.size();
  return PLAINROOT_STATE_OK;
}

plainroot_state_result_v1 plainroot_state_form_snapshot_field_v1(
    const plainroot_state_form_snapshot *snapshot, size_t index,
    plainroot_state_form_field_v1 *field) {
  if (snapshot == nullptr || field == nullptr ||
      field->struct_size < sizeof(plainroot_state_form_field_v1))
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (index >= snapshot->data->fields.size()) return PLAINROOT_STATE_INVALID_KEY;
  const FormFieldData& item = snapshot->data->fields[index];
  const uint32_t struct_size = field->struct_size;
  *field = {};
  field->struct_size = struct_size;
  field->name = item.name.data();
  field->name_size = item.name.size();
  field->baseline = item.baseline.data();
  field->baseline_size = item.baseline.size();
  field->draft = item.draft.data();
  field->draft_size = item.draft.size();
  field->touched = item.touched ? 1 : 0;
  field->dirty = field_is_dirty(item) ? 1 : 0;
  field->has_accepted_value = 1;
  field->accepted_value.struct_size = sizeof(plainroot_state_value_v1);
  write_value(item.accepted_value, field->accepted_value);
  field->has_parsed_value = item.parsed_value ? 1 : 0;
  if (item.parsed_value) {
    field->parsed_value.struct_size = sizeof(plainroot_state_value_v1);
    write_value(*item.parsed_value, field->parsed_value);
  }
  field->validation_state = item.validation_state;
  field->generation = item.generation;
  field->diagnostic_count = static_cast<uint32_t>(item.diagnostics.size());
  return PLAINROOT_STATE_OK;
}

plainroot_state_result_v1 plainroot_state_form_snapshot_diagnostic_v1(
    const plainroot_state_form_snapshot *snapshot, size_t field_index,
    size_t diagnostic_index,
    plainroot_state_form_diagnostic_v1 *diagnostic) {
  if (snapshot == nullptr || diagnostic == nullptr ||
      diagnostic->struct_size <
          sizeof(plainroot_state_form_diagnostic_v1))
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  if (field_index >= snapshot->data->fields.size())
    return PLAINROOT_STATE_INVALID_KEY;
  const auto& diagnostics = snapshot->data->fields[field_index].diagnostics;
  if (diagnostic_index >= diagnostics.size())
    return PLAINROOT_STATE_INVALID_KEY;
  const auto& item = diagnostics[diagnostic_index];
  diagnostic->code = item.code.data();
  diagnostic->code_size = item.code.size();
  diagnostic->message = item.message.data();
  diagnostic->message_size = item.message.size();
  return PLAINROOT_STATE_OK;
}

plainroot_state_result_v1 plainroot_state_form_snapshot_status_v1(
    const plainroot_state_form_snapshot *snapshot, uint8_t *dirty,
    uint8_t *valid, uint8_t *pending) {
  if (snapshot == nullptr || dirty == nullptr || valid == nullptr ||
      pending == nullptr)
    return PLAINROOT_STATE_INVALID_ARGUMENT;
  *dirty = form_is_dirty(snapshot->data->fields) ? 1 : 0;
  *valid = form_is_valid(snapshot->data->fields) ? 1 : 0;
  *pending = form_is_pending(snapshot->data->fields) ? 1 : 0;
  return PLAINROOT_STATE_OK;
}

}  // extern "C"
