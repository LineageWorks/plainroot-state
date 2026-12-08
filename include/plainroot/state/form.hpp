/**
 * @file
 * @brief C++ ownership and typed conveniences for state forms.
 */

#ifndef PLAINROOT_STATE_FORM_HPP
#define PLAINROOT_STATE_FORM_HPP

#include <plainroot/state/state.hpp>
#include <plainroot/state/form.h>

#include <cstdint>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace plainroot::state {

using FormValidationState = plainroot_state_form_validation_state_v1;
using FormValue = std::variant<bool, int64_t, uint64_t, double, std::string>;

struct FormFieldDefinition {
  std::string_view name;
  std::string_view initial_value;
  std::optional<FormValue> accepted_value;

  FormFieldDefinition() = default;
  FormFieldDefinition(std::string_view field_name, std::string_view initial,
                      std::optional<FormValue> accepted = std::nullopt)
      : name(field_name),
        initial_value(initial),
        accepted_value(std::move(accepted)) {}
};

struct FormDiagnostic {
  std::string code;
  std::string message;
};

struct FormValidationRequest {
  std::string field;
  std::string draft;
  uint64_t generation = 0;
};

struct FormFieldSnapshot {
  std::string name;
  std::string baseline;
  std::string draft;
  bool touched = false;
  bool dirty = false;
  std::optional<FormValue> accepted_value;
  std::optional<FormValue> parsed_value;
  FormValidationState validation_state = PLAINROOT_STATE_FORM_UNVALIDATED;
  uint64_t generation = 0;
  std::vector<FormDiagnostic> diagnostics;
};

struct FormOptions {
  uint32_t maximum_fields = 0;
  uint32_t maximum_text_bytes = 0;
  uint64_t maximum_total_bytes = 0;
  uint32_t maximum_diagnostics_per_field = 0;
};

namespace detail {

inline void to_native_form_value(const FormValue& input,
                                 plainroot_state_value_v1& output) {
  output = std::visit(
      [](const auto& value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, std::string>)
          return make_value(std::string_view(value));
        else
          return make_value(value);
      },
      input);
}

inline Result from_native_form_value(const plainroot_state_value_v1& input,
                                     FormValue& output) {
  switch (input.type) {
    case PLAINROOT_STATE_VALUE_BOOL: {
      bool value = false;
      const Result result = read_value(input, value);
      if (result == PLAINROOT_STATE_OK) output = value;
      return result;
    }
    case PLAINROOT_STATE_VALUE_I64: {
      int64_t value = 0;
      const Result result = read_value(input, value);
      if (result == PLAINROOT_STATE_OK) output = value;
      return result;
    }
    case PLAINROOT_STATE_VALUE_U64: {
      uint64_t value = 0;
      const Result result = read_value(input, value);
      if (result == PLAINROOT_STATE_OK) output = value;
      return result;
    }
    case PLAINROOT_STATE_VALUE_F64: {
      double value = 0.0;
      const Result result = read_value(input, value);
      if (result == PLAINROOT_STATE_OK) output = value;
      return result;
    }
    case PLAINROOT_STATE_VALUE_TEXT: {
      std::string value;
      const Result result = read_value(input, value);
      if (result == PLAINROOT_STATE_OK) output = std::move(value);
      return result;
    }
  }
  return PLAINROOT_STATE_TYPE_MISMATCH;
}

}  // namespace detail

class FormSnapshot {
 public:
  FormSnapshot() = default;
  ~FormSnapshot() { reset(); }
  FormSnapshot(const FormSnapshot&) = delete;
  FormSnapshot& operator=(const FormSnapshot&) = delete;
  FormSnapshot(FormSnapshot&& other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}
  FormSnapshot& operator=(FormSnapshot&& other) noexcept {
    if (this != &other) {
      reset();
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  bool valid() const noexcept { return handle_ != nullptr; }
  Result revision(uint64_t& output) const noexcept {
    return handle_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_form_snapshot_revision_v1(handle_, &output);
  }
  Result field_count(size_t& output) const noexcept {
    return handle_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_form_snapshot_field_count_v1(handle_, &output);
  }
  Result field(size_t field_index, FormFieldSnapshot& output) const {
    if (handle_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
    plainroot_state_form_field_v1 field{};
    field.struct_size = sizeof(field);
    const Result result =
        plainroot_state_form_snapshot_field_v1(handle_, field_index, &field);
    if (result != PLAINROOT_STATE_OK) return result;
    try {
      FormFieldSnapshot copied;
      copied.name.assign(field.name, field.name_size);
      copied.baseline.assign(field.baseline, field.baseline_size);
      copied.draft.assign(field.draft, field.draft_size);
      copied.touched = field.touched != 0;
      copied.dirty = field.dirty != 0;
      if (field.has_accepted_value != 0) {
        FormValue value;
        const Result value_result =
            detail::from_native_form_value(field.accepted_value, value);
        if (value_result != PLAINROOT_STATE_OK) return value_result;
        copied.accepted_value = std::move(value);
      }
      if (field.has_parsed_value != 0) {
        FormValue value;
        const Result value_result =
            detail::from_native_form_value(field.parsed_value, value);
        if (value_result != PLAINROOT_STATE_OK) return value_result;
        copied.parsed_value = std::move(value);
      }
      copied.validation_state = field.validation_state;
      copied.generation = field.generation;
      copied.diagnostics.reserve(field.diagnostic_count);
      for (size_t diagnostic_index = 0;
           diagnostic_index < field.diagnostic_count; ++diagnostic_index) {
        plainroot_state_form_diagnostic_v1 diagnostic{};
        diagnostic.struct_size = sizeof(diagnostic);
        const Result diagnostic_result =
            plainroot_state_form_snapshot_diagnostic_v1(
                handle_, field_index, diagnostic_index, &diagnostic);
        if (diagnostic_result != PLAINROOT_STATE_OK)
          return diagnostic_result;
        copied.diagnostics.push_back({
            std::string(diagnostic.code, diagnostic.code_size),
            std::string(diagnostic.message, diagnostic.message_size)});
      }
      output = std::move(copied);
      return PLAINROOT_STATE_OK;
    } catch (const std::bad_alloc&) {
      return PLAINROOT_STATE_OUT_OF_MEMORY;
    } catch (...) {
      return PLAINROOT_STATE_INTERNAL_ERROR;
    }
  }
  Result status(bool& dirty, bool& valid, bool& pending) const noexcept {
    if (handle_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
    uint8_t native_dirty = 0;
    uint8_t native_valid = 0;
    uint8_t native_pending = 0;
    const Result result = plainroot_state_form_snapshot_status_v1(
        handle_, &native_dirty, &native_valid, &native_pending);
    if (result == PLAINROOT_STATE_OK) {
      dirty = native_dirty != 0;
      valid = native_valid != 0;
      pending = native_pending != 0;
    }
    return result;
  }

 private:
  explicit FormSnapshot(plainroot_state_form_snapshot* handle)
      : handle_(handle) {}
  void reset() noexcept {
    plainroot_state_form_snapshot_release_v1(handle_);
    handle_ = nullptr;
  }
  plainroot_state_form_snapshot* handle_ = nullptr;
  friend class FormController;
};

class FormController {
 public:
  FormController() = default;
  ~FormController() { reset_handle(); }
  FormController(const FormController&) = delete;
  FormController& operator=(const FormController&) = delete;
  FormController(FormController&& other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}
  FormController& operator=(FormController&& other) noexcept {
    if (this != &other) {
      reset_handle();
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  static Result create(const std::vector<FormFieldDefinition>& definitions,
                       FormController& output, FormOptions options = {}) {
    try {
      std::vector<plainroot_state_form_field_definition_v1> native;
      native.reserve(definitions.size());
      for (const auto& definition : definitions) {
        plainroot_state_form_field_definition_v1 item{};
        item.struct_size = sizeof(item);
        item.name = definition.name.data();
        item.name_size = definition.name.size();
        item.initial_value = definition.initial_value.data();
        item.initial_value_size = definition.initial_value.size();
        if (definition.accepted_value) {
          item.has_initial_accepted_value = 1;
          detail::to_native_form_value(*definition.accepted_value,
                                       item.initial_accepted_value);
        }
        native.push_back(item);
      }
      plainroot_state_form_options_v1 native_options{};
      native_options.struct_size = sizeof(native_options);
      native_options.maximum_fields = options.maximum_fields;
      native_options.maximum_text_bytes = options.maximum_text_bytes;
      native_options.maximum_total_bytes = options.maximum_total_bytes;
      native_options.maximum_diagnostics_per_field =
          options.maximum_diagnostics_per_field;
      plainroot_state_form* handle = nullptr;
      const Result result = plainroot_state_form_create_v1(
          native.data(), native.size(), &native_options, &handle);
      if (result == PLAINROOT_STATE_OK) {
        output.reset_handle();
        output.handle_ = handle;
      }
      return result;
    } catch (const std::bad_alloc&) {
      return PLAINROOT_STATE_OUT_OF_MEMORY;
    } catch (...) {
      return PLAINROOT_STATE_INTERNAL_ERROR;
    }
  }

  bool valid() const noexcept { return handle_ != nullptr; }

  /* Borrowed C handle for adapters. The handle remains valid while this
   * controller stays alive; adapters that outlive the call must retain it. */
  plainroot_state_form* native_handle() const noexcept { return handle_; }

  Result set_draft(std::string_view field, std::string_view draft,
                   uint64_t& generation, bool mark_touched = true) noexcept {
    return handle_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_form_set_draft_v1(
              handle_, field.data(), field.size(), draft.data(), draft.size(),
              mark_touched ? 1 : 0, &generation);
  }
  Result set_touched(std::string_view field, bool touched) noexcept {
    return handle_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_form_set_touched_v1(
              handle_, field.data(), field.size(), touched ? 1 : 0);
  }
  Result begin_validation(std::string_view field,
                          uint64_t& generation) noexcept {
    return handle_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_form_begin_validation_v1(
              handle_, field.data(), field.size(), &generation);
  }
  Result begin_validation(std::string_view field,
                          FormValidationRequest& request) {
    uint64_t generation = 0;
    const Result begin_result = begin_validation(field, generation);
    if (begin_result != PLAINROOT_STATE_OK) return begin_result;
    FormSnapshot current;
    const Result snapshot_result = snapshot(current);
    if (snapshot_result != PLAINROOT_STATE_OK) return snapshot_result;
    size_t count = 0;
    const Result count_result = current.field_count(count);
    if (count_result != PLAINROOT_STATE_OK) return count_result;
    try {
      for (size_t index = 0; index < count; ++index) {
        FormFieldSnapshot value;
        const Result field_result = current.field(index, value);
        if (field_result != PLAINROOT_STATE_OK) return field_result;
        if (value.name != field) continue;
        if (value.generation != generation ||
            value.validation_state != PLAINROOT_STATE_FORM_PENDING)
          return PLAINROOT_STATE_STALE;
        FormValidationRequest copied;
        copied.field = std::move(value.name);
        copied.draft = std::move(value.draft);
        copied.generation = generation;
        request = std::move(copied);
        return PLAINROOT_STATE_OK;
      }
      return PLAINROOT_STATE_UNKNOWN_KEY;
    } catch (const std::bad_alloc&) {
      return PLAINROOT_STATE_OUT_OF_MEMORY;
    } catch (...) {
      return PLAINROOT_STATE_INTERNAL_ERROR;
    }
  }
  Result complete_validation(std::string_view field, uint64_t generation,
                             bool valid,
                             const std::vector<FormDiagnostic>& diagnostics,
                             bool& applied,
                             const std::optional<FormValue>& parsed_value =
                                 std::nullopt) {
    if (handle_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
    try {
      std::vector<plainroot_state_form_diagnostic_v1> native;
      native.reserve(diagnostics.size());
      for (const auto& diagnostic : diagnostics) {
        plainroot_state_form_diagnostic_v1 item{};
        item.struct_size = sizeof(item);
        item.code = diagnostic.code.data();
        item.code_size = diagnostic.code.size();
        item.message = diagnostic.message.data();
        item.message_size = diagnostic.message.size();
        native.push_back(item);
      }
      plainroot_state_value_v1 native_parsed_value{};
      const plainroot_state_value_v1* parsed_value_pointer = nullptr;
      if (parsed_value) {
        detail::to_native_form_value(*parsed_value, native_parsed_value);
        parsed_value_pointer = &native_parsed_value;
      }
      uint8_t native_applied = 0;
      const Result result = plainroot_state_form_complete_validation_v1(
          handle_, field.data(), field.size(), generation, valid ? 1 : 0,
          parsed_value_pointer, native.data(), native.size(), &native_applied);
      applied = native_applied != 0;
      return result;
    } catch (const std::bad_alloc&) {
      return PLAINROOT_STATE_OUT_OF_MEMORY;
    } catch (...) {
      return PLAINROOT_STATE_INTERNAL_ERROR;
    }
  }
  Result clear_validation(std::string_view field) noexcept {
    return handle_ == nullptr
        ? PLAINROOT_STATE_INVALID_ARGUMENT
        : plainroot_state_form_clear_validation_v1(
              handle_, field.data(), field.size());
  }
  Result accept() noexcept {
    return handle_ == nullptr ? PLAINROOT_STATE_INVALID_ARGUMENT
                              : plainroot_state_form_accept_v1(handle_);
  }
  Result reset() noexcept {
    return handle_ == nullptr ? PLAINROOT_STATE_INVALID_ARGUMENT
                              : plainroot_state_form_reset_v1(handle_);
  }
  Result snapshot(FormSnapshot& output) const noexcept {
    if (handle_ == nullptr) return PLAINROOT_STATE_INVALID_ARGUMENT;
    plainroot_state_form_snapshot* snapshot = nullptr;
    const Result result =
        plainroot_state_form_snapshot_acquire_v1(handle_, &snapshot);
    if (result == PLAINROOT_STATE_OK) {
      output.reset();
      output.handle_ = snapshot;
    }
    return result;
  }

 private:
  void reset_handle() noexcept {
    plainroot_state_form_release_v1(handle_);
    handle_ = nullptr;
  }
  plainroot_state_form* handle_ = nullptr;
};

}  // namespace plainroot::state

#endif
