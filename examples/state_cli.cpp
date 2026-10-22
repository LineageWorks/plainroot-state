#include <plainroot/state/state.hpp>
#include <plainroot/state/form.hpp>

#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using plainroot::state::Key;
using plainroot::state::KeyDefinition;
using plainroot::state::Result;
using plainroot::state::Snapshot;
using plainroot::state::Store;
using plainroot::state::Transaction;
using plainroot::state::ValueType;

bool report(Result result, const char* operation) {
  if (result == PLAINROOT_STATE_OK || result == PLAINROOT_STATE_UNCHANGED)
    return true;
  std::cerr << operation << " failed: "
            << plainroot_state_result_name_v1(result) << '\n';
  return false;
}

}  // namespace

int main() {
  Store store;
  const std::vector<KeyDefinition> definitions = {
      {"appearance.dark_mode", PLAINROOT_STATE_VALUE_BOOL},
      {"audio.volume", PLAINROOT_STATE_VALUE_F64},
      {"profile.name", PLAINROOT_STATE_VALUE_TEXT},
  };
  if (!report(Store::create(definitions, store), "create store")) return 1;

  Key<bool> dark_mode;
  Key<double> volume;
  Key<std::string> profile_name;
  if (!report(store.key("appearance.dark_mode", dark_mode), "get dark_mode key") ||
      !report(store.key("audio.volume", volume), "get volume key") ||
      !report(store.key("profile.name", profile_name), "get profile key"))
    return 1;

  Snapshot original;
  if (!report(store.snapshot(original), "acquire initial snapshot")) return 1;
  std::optional<bool> initially_dark;
  if (original.get(dark_mode, initially_dark) != PLAINROOT_STATE_NOT_SET) {
    std::cerr << "new store values should begin unset\n";
    return 1;
  }

  Transaction initial_update;
  if (!report(original.begin(initial_update), "begin initial update") ||
      !report(initial_update.set(dark_mode, true), "set dark_mode") ||
      !report(initial_update.set(volume, 0.65), "set volume") ||
      !report(initial_update.set_text(profile_name, "Alex"), "set profile"))
    return 1;

  uint64_t revision = 0;
  if (!report(initial_update.commit(revision), "commit initial update")) return 1;
  std::cout << "committed revision " << revision << " with three values\n";

  Snapshot current;
  if (!report(store.snapshot(current), "acquire current snapshot")) return 1;
  std::optional<bool> dark;
  std::optional<double> current_volume;
  std::optional<std::string> name;
  if (!report(current.get(dark_mode, dark), "read dark_mode") ||
      !report(current.get(volume, current_volume), "read volume") ||
      !report(current.get(profile_name, name), "read profile"))
    return 1;
  std::cout << std::boolalpha << "dark mode: " << *dark
            << ", volume: " << std::fixed << std::setprecision(2)
            << *current_volume << ", profile: " << *name << '\n';

  Transaction update_a;
  Transaction update_b;
  if (!report(current.begin(update_a), "begin update A") ||
      !report(current.begin(update_b), "begin update B") ||
      !report(update_a.set(volume, 0.80), "edit update A") ||
      !report(update_b.set(volume, 0.30), "edit update B"))
    return 1;
  if (!report(update_a.commit(revision), "commit update A")) return 1;
  const Result stale_result = update_b.commit(revision);
  if (stale_result != PLAINROOT_STATE_CONFLICT) {
    std::cerr << "expected stale update B to conflict, got "
              << plainroot_state_result_name_v1(stale_result) << '\n';
    return 1;
  }
  std::cout << "stale update B rejected with a whole-store revision conflict\n";

  using plainroot::state::FormController;
  using plainroot::state::FormDiagnostic;
  using plainroot::state::FormFieldDefinition;
  using plainroot::state::FormFieldSnapshot;
  using plainroot::state::FormSnapshot;
  FormController profile_form;
  if (!report(FormController::create(
                  {FormFieldDefinition{"display_name", ""},
                   FormFieldDefinition{"email", ""}},
                  profile_form),
              "create profile form"))
    return 1;

  uint64_t field_generation = 0;
  if (!report(profile_form.set_draft("display_name", "Ada", field_generation),
              "edit display name") ||
      !report(profile_form.set_draft("email", "", field_generation),
              "edit email"))
    return 1;

  bool validation_applied = false;
  const std::vector<std::pair<std::string_view, std::string_view>> inputs = {
      {"display_name", "Ada"}, {"email", ""}};
  for (const auto& [field, value] : inputs) {
    uint64_t generation = 0;
    if (!report(profile_form.begin_validation(field, generation),
                "start form validation"))
      return 1;
    const bool nonempty = !value.empty();
    std::vector<FormDiagnostic> diagnostics;
    if (!nonempty)
      diagnostics.push_back({"required", "This field is required"});
    if (!report(profile_form.complete_validation(field, generation, nonempty,
                                                  diagnostics,
                                                  validation_applied),
                "complete form validation") ||
        !validation_applied)
      return 1;
  }

  FormSnapshot form_snapshot;
  if (!report(profile_form.snapshot(form_snapshot), "read form snapshot"))
    return 1;
  FormFieldSnapshot display_name;
  if (!report(form_snapshot.field(0, display_name), "read form field"))
    return 1;
  FormFieldSnapshot email_field;
  if (!report(form_snapshot.field(1, email_field), "read email feedback"))
    return 1;
  std::cout << "form draft: " << display_name.draft
            << (display_name.dirty ? " (dirty)" : " (clean)")
            << ", validation: "
            << (display_name.validation_state == PLAINROOT_STATE_FORM_VALID
                    ? "valid"
                    : "not valid")
            << '\n';
  if (!email_field.diagnostics.empty())
    std::cout << "email feedback [" << email_field.diagnostics[0].code
              << "]: " << email_field.diagnostics[0].message << '\n';
  if (!report(profile_form.set_draft("email", "ada@example.org",
                                     field_generation),
              "correct email"))
    return 1;
  uint64_t email_generation = 0;
  if (!report(profile_form.begin_validation("email", email_generation),
              "restart email validation") ||
      !report(profile_form.complete_validation("email", email_generation,
                                                true, {}, validation_applied),
              "complete email validation") ||
      !validation_applied)
    return 1;
  if (!report(profile_form.accept(), "accept validated form")) return 1;
  return 0;
}
