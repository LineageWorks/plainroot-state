#include <plainroot/state/state.hpp>

#include <array>
#include <barrier>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <optional>
#include <thread>
#include <vector>

namespace {

constexpr size_t writer_count = 8;

bool check(bool condition, const char* expression, int line) {
  if (condition) return true;
  std::cerr << "concurrency-test:" << line << ": " << expression << '\n';
  return false;
}

#define CHECK(condition) \
  do { \
    if (!check((condition), #condition, __LINE__)) return 1; \
  } while (false)

}  // namespace

int main() {
  using namespace plainroot::state;

  Store store;
  if (Store::create({{"value", PLAINROOT_STATE_VALUE_I64}}, store) !=
      PLAINROOT_STATE_OK) {
    std::cerr << "concurrency-test: failed to create store\n";
    return 1;
  }
  Key<int64_t> value;
  if (store.key("value", value) != PLAINROOT_STATE_OK) {
    std::cerr << "concurrency-test: failed to acquire key\n";
    return 1;
  }
  Snapshot base;
  if (store.snapshot(base) != PLAINROOT_STATE_OK) {
    std::cerr << "concurrency-test: failed to acquire snapshot\n";
    return 1;
  }

  std::array<Result, writer_count> setup_results{};
  std::array<Result, writer_count> commit_results{};
  std::array<uint64_t, writer_count> revisions{};
  std::barrier start(static_cast<std::ptrdiff_t>(writer_count + 1));
  std::vector<std::thread> writers;
  writers.reserve(writer_count);
  for (size_t index = 0; index < writer_count; ++index) {
    writers.emplace_back([&, index] {
      Transaction transaction;
      setup_results[index] = base.begin(transaction);
      if (setup_results[index] == PLAINROOT_STATE_OK) {
        setup_results[index] = transaction.set(
            value, static_cast<int64_t>(index + 1));
      }
      start.arrive_and_wait();
      if (setup_results[index] == PLAINROOT_STATE_OK) {
        commit_results[index] = transaction.commit(revisions[index]);
      } else {
        commit_results[index] = setup_results[index];
      }
    });
  }

  start.arrive_and_wait();
  for (auto& writer : writers) writer.join();

  size_t committed = 0;
  size_t conflicts = 0;
  for (size_t index = 0; index < writer_count; ++index) {
    if (setup_results[index] != PLAINROOT_STATE_OK) {
      std::cerr << "concurrency-test: transaction setup failed: "
                << plainroot_state_result_name_v1(setup_results[index])
                << '\n';
      return 1;
    }
    if (commit_results[index] == PLAINROOT_STATE_OK) {
      ++committed;
      if (revisions[index] != 1) {
        std::cerr << "concurrency-test: winning revision was not one\n";
        return 1;
      }
    } else if (commit_results[index] == PLAINROOT_STATE_CONFLICT) {
      ++conflicts;
    } else {
      std::cerr << "concurrency-test: unexpected commit result: "
                << plainroot_state_result_name_v1(commit_results[index])
                << '\n';
      return 1;
    }
  }
  CHECK(committed == 1);
  CHECK(conflicts == writer_count - 1);

  Snapshot current;
  CHECK(store.snapshot(current) == PLAINROOT_STATE_OK);
  uint64_t revision = 0;
  CHECK(current.revision(revision) == PLAINROOT_STATE_OK);
  CHECK(revision == 1);
  std::optional<int64_t> stored;
  CHECK(current.get(value, stored) == PLAINROOT_STATE_OK);
  CHECK(stored && *stored >= 1 && *stored <=
            static_cast<int64_t>(writer_count));

  std::cout << "concurrency tests passed\n";
  return 0;
}
