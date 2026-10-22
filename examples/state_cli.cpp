#include <plainroot/state/state.hpp>

#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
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
  return 0;
}
