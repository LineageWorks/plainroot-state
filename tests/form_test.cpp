#include <plainroot/state/form.hpp>

#include <iostream>
#include <string_view>
#include <vector>

namespace {

using namespace std::literals;
using namespace plainroot::state;

bool check(bool condition, std::string_view expression, int line) {
  if (condition) return true;
  std::cerr << "state-form-test:" << line << ": " << expression << '\n';
  return false;
}

#define CHECK(expression) \
  do { \
    if (!check((expression), #expression, __LINE__)) return false; \
  } while (false)

bool test_form_lifecycle_and_stale_results() {
  FormController form;
  CHECK(FormController::create({{"title", "First"sv},
                                {"description", "Initial details"sv}},
                               form) == PLAINROOT_STATE_OK);
  CHECK(form.native_handle() != nullptr);

  FormSnapshot initial;
  CHECK(form.snapshot(initial) == PLAINROOT_STATE_OK);
  uint64_t revision = 99;
  CHECK(initial.revision(revision) == PLAINROOT_STATE_OK && revision == 0);
  bool dirty = true;
  bool valid = true;
  bool pending = true;
  CHECK(initial.status(dirty, valid, pending) == PLAINROOT_STATE_OK);
  CHECK(!dirty && !valid && !pending);

  size_t count = 0;
  CHECK(initial.field_count(count) == PLAINROOT_STATE_OK && count == 2);
  FormFieldSnapshot title;
  CHECK(initial.field(0, title) == PLAINROOT_STATE_OK);
  CHECK(title.name == "title" && title.baseline == "First" &&
        title.draft == "First" && !title.dirty && !title.touched &&
        title.validation_state == PLAINROOT_STATE_FORM_UNVALIDATED);

  uint64_t edit_generation = 0;
  CHECK(form.set_draft("title"sv, "Updated"sv, edit_generation) ==
        PLAINROOT_STATE_OK);
  CHECK(form.set_draft("title"sv, "Updated"sv, edit_generation) ==
        PLAINROOT_STATE_UNCHANGED);

  uint64_t first_request = 0;
  uint64_t current_request = 0;
  CHECK(form.begin_validation("title"sv, first_request) == PLAINROOT_STATE_OK);
  FormValidationRequest request;
  CHECK(form.begin_validation("title"sv, request) == PLAINROOT_STATE_OK);
  current_request = request.generation;
  CHECK(request.field == "title" && request.draft == "Updated");
  CHECK(current_request > first_request && current_request > edit_generation);

  bool applied = true;
  CHECK(form.complete_validation(
            "title"sv, first_request, false,
            {{"required", "A title is required"}}, applied) ==
        PLAINROOT_STATE_STALE);
  CHECK(!applied);
  CHECK(form.complete_validation("title"sv, current_request, true, {},
                                 applied) == PLAINROOT_STATE_OK);
  CHECK(applied);

  uint64_t description_request = 0;
  CHECK(form.set_touched("description"sv, true) == PLAINROOT_STATE_OK);
  CHECK(form.begin_validation("description"sv, description_request) ==
        PLAINROOT_STATE_OK);
  CHECK(form.complete_validation(
            "description"sv, description_request, false,
            {{"too_short", "Add a little more detail"}}, applied) ==
        PLAINROOT_STATE_OK);
  CHECK(applied);

  FormSnapshot invalid_form;
  CHECK(form.snapshot(invalid_form) == PLAINROOT_STATE_OK);
  CHECK(invalid_form.status(dirty, valid, pending) == PLAINROOT_STATE_OK);
  CHECK(dirty && !valid && !pending);
  FormFieldSnapshot description;
  CHECK(invalid_form.field(1, description) == PLAINROOT_STATE_OK);
  CHECK(!description.dirty && description.touched &&
        description.validation_state == PLAINROOT_STATE_FORM_INVALID &&
        description.diagnostics.size() == 1 &&
        description.diagnostics[0].code == "too_short");
  CHECK(form.accept() == PLAINROOT_STATE_REJECTED);

  CHECK(form.clear_validation("description"sv) == PLAINROOT_STATE_OK);
  FormSnapshot cleared_validation;
  CHECK(form.snapshot(cleared_validation) == PLAINROOT_STATE_OK);
  CHECK(cleared_validation.field(1, description) == PLAINROOT_STATE_OK);
  CHECK(description.draft == "Initial details" && description.touched &&
        description.validation_state == PLAINROOT_STATE_FORM_UNVALIDATED &&
        description.diagnostics.empty());
  CHECK(form.clear_validation("description"sv) == PLAINROOT_STATE_UNCHANGED);

  uint64_t stale_after_reset = 0;
  CHECK(form.begin_validation("title"sv, stale_after_reset) ==
        PLAINROOT_STATE_OK);
  CHECK(form.reset() == PLAINROOT_STATE_OK);
  CHECK(form.complete_validation("title"sv, stale_after_reset, true, {},
                                 applied) == PLAINROOT_STATE_STALE);
  CHECK(!applied);

  FormSnapshot reset_form;
  CHECK(form.snapshot(reset_form) == PLAINROOT_STATE_OK);
  CHECK(reset_form.status(dirty, valid, pending) == PLAINROOT_STATE_OK);
  CHECK(!dirty && !valid && !pending);
  CHECK(reset_form.field(0, title) == PLAINROOT_STATE_OK);
  CHECK(title.draft == "First" && title.baseline == "First" &&
        !title.touched && title.diagnostics.empty());
  // Retained snapshots remain immutable after later changes.
  CHECK(initial.field(0, title) == PLAINROOT_STATE_OK && title.draft == "First");

  CHECK(form.set_draft("title"sv, "Saved"sv, edit_generation) ==
        PLAINROOT_STATE_OK);
  CHECK(form.set_draft("description"sv, "New details"sv,
                       edit_generation) == PLAINROOT_STATE_OK);
  for (const auto& field : {"title"sv, "description"sv}) {
    uint64_t request = 0;
    CHECK(form.begin_validation(field, request) == PLAINROOT_STATE_OK);
    CHECK(form.complete_validation(field, request, true, {}, applied) ==
          PLAINROOT_STATE_OK);
    CHECK(applied);
  }
  CHECK(form.accept() == PLAINROOT_STATE_OK);
  FormSnapshot accepted;
  CHECK(form.snapshot(accepted) == PLAINROOT_STATE_OK);
  CHECK(accepted.status(dirty, valid, pending) == PLAINROOT_STATE_OK);
  CHECK(!dirty && valid && !pending);
  CHECK(accepted.field(0, title) == PLAINROOT_STATE_OK);
  CHECK(title.baseline == "Saved" && title.draft == "Saved" &&
        !title.touched && title.validation_state == PLAINROOT_STATE_FORM_VALID);
  CHECK(form.accept() == PLAINROOT_STATE_UNCHANGED);
  return true;
}

bool test_validation_contracts_and_limits() {
  FormController form;
  FormOptions options;
  options.maximum_text_bytes = 24;
  options.maximum_total_bytes = 128;
  options.maximum_diagnostics_per_field = 1;
  CHECK(FormController::create({{"query", ""sv}}, form, options) ==
        PLAINROOT_STATE_OK);
  uint64_t generation = 0;
  CHECK(form.set_draft("query"sv, std::string(25, 'x'), generation) ==
        PLAINROOT_STATE_LIMIT_EXCEEDED);
  CHECK(form.set_draft("missing"sv, "x"sv, generation) ==
        PLAINROOT_STATE_UNKNOWN_KEY);
  CHECK(form.set_touched("query"sv, true) == PLAINROOT_STATE_OK);
  CHECK(form.begin_validation("query"sv, generation) == PLAINROOT_STATE_OK);
  bool applied = true;
  CHECK(form.complete_validation(
            "query"sv, generation, false,
            {{"first", "One issue"}, {"second", "Another issue"}}, applied) ==
        PLAINROOT_STATE_LIMIT_EXCEEDED);
  CHECK(!applied);
  // The rejected completion leaves the validation attempt pending, allowing
  // the caller to retry with a bounded result payload.
  CHECK(form.complete_validation("query"sv, generation, false,
                                 {{"required", "Enter a value"}}, applied) ==
        PLAINROOT_STATE_OK);
  CHECK(applied);
  CHECK(form.reset() == PLAINROOT_STATE_OK);
  return true;
}

bool test_parsed_and_accepted_values() {
  FormController form;
  CHECK(FormController::create(
            {FormFieldDefinition{"age", "4", FormValue{int64_t{4}}}},
            form) == PLAINROOT_STATE_OK);
  FormSnapshot before;
  CHECK(form.snapshot(before) == PLAINROOT_STATE_OK);
  FormFieldSnapshot field;
  CHECK(before.field(0, field) == PLAINROOT_STATE_OK);
  CHECK(field.accepted_value.has_value() &&
        std::get<int64_t>(*field.accepted_value) == 4);

  uint64_t generation = 0;
  CHECK(form.set_draft("age"sv, "5"sv, generation) == PLAINROOT_STATE_OK);
  CHECK(form.begin_validation("age"sv, generation) == PLAINROOT_STATE_OK);
  bool applied = false;
  CHECK(form.complete_validation("age"sv, generation, true, {}, applied,
                                 FormValue{int64_t{5}}) ==
        PLAINROOT_STATE_OK);
  CHECK(applied);

  FormSnapshot parsed;
  CHECK(form.snapshot(parsed) == PLAINROOT_STATE_OK);
  CHECK(parsed.field(0, field) == PLAINROOT_STATE_OK);
  CHECK(field.draft == "5" && field.baseline == "4" && field.dirty &&
        field.parsed_value.has_value() &&
        std::get<int64_t>(*field.parsed_value) == 5 &&
        std::get<int64_t>(*field.accepted_value) == 4);
  CHECK(form.accept() == PLAINROOT_STATE_OK);

  FormSnapshot accepted;
  CHECK(form.snapshot(accepted) == PLAINROOT_STATE_OK);
  CHECK(accepted.field(0, field) == PLAINROOT_STATE_OK);
  CHECK(field.draft == "5" && field.baseline == "5" && !field.dirty &&
        std::get<int64_t>(*field.accepted_value) == 5 &&
        std::get<int64_t>(*field.parsed_value) == 5);
  // A retained snapshot keeps the previous typed accepted value.
  CHECK(before.field(0, field) == PLAINROOT_STATE_OK &&
        std::get<int64_t>(*field.accepted_value) == 4);

  FormController typed_from_text;
  CHECK(FormController::create({FormFieldDefinition{"count", "5"}},
                               typed_from_text) == PLAINROOT_STATE_OK);
  uint64_t typed_generation = 0;
  CHECK(typed_from_text.begin_validation("count"sv, typed_generation) ==
        PLAINROOT_STATE_OK);
  CHECK(typed_from_text.complete_validation(
            "count"sv, typed_generation, true, {}, applied,
            FormValue{int64_t{5}}) == PLAINROOT_STATE_OK);
  FormSnapshot typed_snapshot;
  CHECK(typed_from_text.snapshot(typed_snapshot) == PLAINROOT_STATE_OK);
  CHECK(typed_snapshot.field(0, field) == PLAINROOT_STATE_OK);
  CHECK(field.dirty && field.draft == field.baseline &&
        std::holds_alternative<std::string>(*field.accepted_value) &&
        std::get<int64_t>(*field.parsed_value) == 5);
  CHECK(typed_from_text.accept() == PLAINROOT_STATE_OK);
  CHECK(typed_from_text.snapshot(typed_snapshot) == PLAINROOT_STATE_OK);
  CHECK(typed_snapshot.field(0, field) == PLAINROOT_STATE_OK);
  CHECK(!field.dirty && std::get<int64_t>(*field.accepted_value) == 5);
  return true;
}

}  // namespace

int main() {
  return test_form_lifecycle_and_stale_results() &&
                 test_validation_contracts_and_limits() &&
                 test_parsed_and_accepted_values()
             ? 0
             : 1;
}
